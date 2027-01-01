namespace $ {

	const reserved = new Set([ 'return', 'if', 'else', 'true', 'false', 'none' ])

	const prims = new Set([ 'int', 'float', 'bool', 'text' ])

	const levels = [
		[ '??' ],
		[ '||' ],
		[ '&&' ],
		[ '==', '!=' ],
		[ '<', '<=', '>', '>=' ],
		[ '+', '-' ],
		[ '*', '/', '%' ],
	]

	const escapes: Record< string, string > = { n: '\n', r: '\r', t: '\t', '"': '"', '\\': '\\', '{': '{', '}': '}' }

	function close( raw: string, open: number ) {
		let depth = 0
		let index = open

		while( index < raw.length ) {
			const char = raw[ index ]
			if( char === '\\' ) {
				index += 2
				continue
			}
			if( char === '"' ) {
				index += 1
				while( index < raw.length && raw[ index ] !== '"' ) index += raw[ index ] === '\\' ? 2 : 1
			}
			if( char === '{' ) depth += 1
			if( char === '}' ) {
				depth -= 1
				if( !depth ) return index
			}
			index += 1
		}

		return -1
	}

	class Parser {

		pos = 0
		bare = false

		constructor(
			readonly tokens: $wire_lex_token[],
			readonly lines: string[],
		) {}

		peek( offset = 0 ) {
			return this.tokens[ Math.min( this.pos + offset, this.tokens.length - 1 ) ]
		}

		is( text: string, offset = 0 ) {
			const token = this.peek( offset )
			return ( token.kind === 'punct' || token.kind === 'name' ) && token.text === text
		}

		next() {
			const token = this.peek()
			if( token.kind !== 'end' ) this.pos += 1
			return token
		}

		nest< Result >( bare: boolean, task: () => Result ) {
			const prev = this.bare
			this.bare = bare
			try {
				return task()
			} finally {
				this.bare = prev
			}
		}

		fail( token: $wire_lex_token, reason: string ): never {
			return $mol_fail( new $mol_error_syntax( reason, this.lines[ token.span.row - 1 ] ?? '', token.span ) )
		}

		expect( text: string ) {
			if( !this.is( text ) ) this.fail( this.peek(), `Expected ${ text }` )
			return this.next()
		}

		skip( text: string ) {
			if( this.is( text ) ) this.next()
		}

		name() {
			const token = this.peek()
			if( token.kind !== 'name' ) this.fail( token, 'Expected name' )
			return this.next()
		}

		value_name() {
			const token = this.peek()
			if( token.kind === 'name' && reserved.has( token.text ) ) this.fail( token, `'${ token.text }' is a keyword, it can't be a value here` )
			return this.name()
		}

		lead( text: string ) {
			return this.is( text ) && this.peek( 1 ).kind === 'name'
		}

		fqn() {
			const token = this.peek()
			if( token.kind !== 'fqn' ) this.fail( token, 'Expected FQN name' )
			return this.next()
		}

		module( uri: string ): $wire_ast_module {
			const decls = [] as $wire_ast_decl[]
			while( this.peek().kind !== 'end' ) decls.push( this.decl() )
			return { uri, decls }
		}

		decl(): $wire_ast_decl {
			const start = this.peek()

			if( this.is( 'type' ) ) {
				this.next()
				const name = this.fqn().text
				const fields = [] as $wire_ast_field[]
				this.expect( '{' )
				while( !this.is( '}' ) ) {
					const field = this.name()
					this.expect( ':' )
					fields.push({ name: field.text, type: this.type(), span: field.span })
					this.skip( ',' )
				}
				this.expect( '}' )
				return { kind: 'record', name, fields, span: start.span }
			}

			if( this.is( 'object' ) ) {
				this.next()
				const name = this.fqn().text
				const members = [] as $wire_ast_member[]
				this.expect( '{' )
				while( !this.is( '}' ) ) members.push( this.member() )
				this.expect( '}' )
				return { kind: 'object', name, members, span: start.span }
			}

			return this.fail( start, 'Expected type or object' )
		}

		member(): $wire_ast_member {
			const start = this.peek()

			if( this.lead( 'action' ) ) {
				this.next()
				const name = this.name()
				const params = this.params()
				const type = this.is( ':' ) ? ( this.next(), this.type() ) : null
				if( !this.is( '{' ) ) return { kind: 'foreign', name: name.text, effect: true, params, type, span: name.span }
				if( type ) this.fail( this.peek(), 'Only a foreign action has a type' )
				const body = this.block()
				return { kind: 'action', name: name.text, params, body, span: name.span }
			}

			const solid = this.lead( 'solid' )
			if( solid ) this.next()

			const name = this.name()
			const braced = this.is( '(' )
			const params = braced ? this.params() : []
			const type = this.is( ':' ) ? ( this.next(), this.type() ) : null

			if( this.is( '=' ) ) this.fail( this.peek(), 'Write the body: { return … }' )

			if( this.is( '{' ) ) {
				this.next()
				this.expect( 'return' )
				const body = this.expr()
				this.expect( '}' )
				return { kind: 'memo', name: name.text, solid, params, type, body, span: name.span }
			}

			if( !solid && braced && type ) return { kind: 'foreign', name: name.text, effect: false, params, type, span: name.span }

			if( solid || braced || !type ) this.fail( this.peek(), 'Expected {' )

			return { kind: 'abstract', name: name.text, type: type!, span: start.span }
		}

		block() {
			const body = [] as $wire_ast_stmt[]
			this.expect( '{' )
			while( !this.is( '}' ) ) body.push( this.statement() )
			this.expect( '}' )
			return body
		}

		statement(): $wire_ast_stmt {
			const start = this.peek()

			if( this.is( 'if' ) ) {
				this.next()
				const test = this.nest( true, () => this.expr() )
				const then = this.block()
				if( !this.is( 'else' ) ) return { kind: 'if', test, then, else: [], span: start.span }
				this.next()
				const other = this.is( 'if' ) ? [ this.statement() ] : this.block()
				return { kind: 'if', test, then, else: other, span: start.span }
			}

			if( this.is( 'else' ) ) this.fail( start, 'else without if' )

			const statement = this.expr()
			if( statement.kind === 'cond' ) {
				this.fail( this.tokens.find( token => token.span === statement.span )!, 'Use if … { … } else { … } for branches in action' )
			}

			return statement
		}

		params() {
			const params = [] as $wire_ast_param[]
			this.expect( '(' )

			while( !this.is( ')' ) ) {
				const name = this.name()
				const next = this.is( '?' )
				if( next ) this.next()
				this.expect( ':' )
				params.push({ name: name.text, type: this.type(), next, span: name.span })
				if( !this.is( ')' ) ) this.expect( ',' )
			}

			this.expect( ')' )

			const nexts = params.filter( param => param.next )
			if( nexts.length > 1 || ( nexts.length && !params.at( -1 )!.next ) ) {
				this.fail( this.tokens.find( token => token.span === nexts[0].span )!, 'Only the last param can be next' )
			}

			return params
		}

		type(): $wire_ast_type {
			const token = this.peek()
			let type: $wire_ast_type

			if( token.kind === 'fqn' ) {
				this.next()
				type = { kind: 'ref', name: token.text, span: token.span }
			} else if( token.kind === 'name' && prims.has( token.text ) ) {
				this.next()
				type = { kind: 'prim', name: token.text as 'int', span: token.span }
			} else if( token.kind === 'name' && token.text === 'list' ) {
				this.next()
				type = { kind: 'list', item: this.type(), span: token.span }
			} else if( token.kind === 'name' && token.text === 'dict' ) {
				this.next()
				const key = this.type()
				type = { kind: 'dict', key, item: this.type(), span: token.span }
			} else {
				return this.fail( token, 'Expected type' )
			}

			while( this.is( '?' ) ) {
				const mark = this.next()
				type = { kind: 'maybe', item: type, span: mark.span }
			}

			return type
		}

		expr(): $wire_ast_expr {
			const test = this.binary( 0 )
			if( !this.is( '?' ) ) return test

			const mark = this.next()
			const then = this.expr()
			this.expect( ':' )
			return { kind: 'cond', test, then, else: this.expr(), span: mark.span }
		}

		binary( level: number ): $wire_ast_expr {
			if( level === levels.length ) return this.unary()

			let left = this.binary( level + 1 )

			while( levels[ level ].some( op => this.peek().kind === 'punct' && this.is( op ) ) ) {
				const op = this.next()
				left = { kind: 'binary', op: op.text, left, right: this.binary( level + 1 ), span: op.span }
			}

			return left
		}

		unary(): $wire_ast_expr {
			if( this.is( '-' ) || this.is( '!' ) ) {
				const op = this.next()
				return { kind: 'unary', op: op.text, value: this.unary(), span: op.span }
			}
			return this.postfix()
		}

		postfix(): $wire_ast_expr {
			let value = this.primary()

			while( true ) {

				if( this.is( '(' ) ) {
					const mark = this.next()
					const args = [] as $wire_ast_expr[]
					while( !this.is( ')' ) ) {
						args.push( this.nest( false, () => this.expr() ) )
						if( !this.is( ')' ) ) this.expect( ',' )
					}
					this.expect( ')' )
					value = { kind: 'call', callee: value, args, span: mark.span }
					continue
				}

				if( this.is( '.' ) || this.is( '?.' ) ) {
					const mark = this.next()
					const name = this.peek()
					if( name.kind !== 'name' ) this.fail( name, 'Expected name' )
					this.next()
					value = { kind: 'field', target: value, name: name.text, maybe: mark.text === '?.', span: name.span }
					continue
				}

				return value
			}
		}

		primary(): $wire_ast_expr {
			const token = this.peek()

			if( token.kind === 'number' ) {
				this.next()
				return { kind: 'number', value: Number( token.text ), float: token.text.includes( '.' ), span: token.span }
			}

			if( token.kind === 'text' ) {
				this.next()
				return { kind: 'text', parts: this.text( token ), span: token.span }
			}

			if( token.kind === 'name' ) {
				if( token.text === 'true' || token.text === 'false' ) {
					this.next()
					return { kind: 'bool', value: token.text === 'true', span: token.span }
				}
				if( token.text === 'none' ) {
					this.next()
					return { kind: 'none', span: token.span }
				}
				return { kind: 'name', name: this.value_name().text, span: token.span }
			}

			if( token.kind === 'fqn' ) {
				this.next()

				if( this.is( '(' ) ) {
					this.next()
					if( !this.is( ')' ) ) this.fail( this.peek(), 'Objects take no arguments, bind properties with <=' )
					this.next()
					return { kind: 'make', type: token.text, entries: [], span: token.span }
				}

				if( this.is( '{' ) && !this.bare ) {
					return { kind: 'make', type: token.text, entries: this.entries(), span: token.span }
				}

				return { kind: 'name', name: token.text, span: token.span }
			}

			if( this.is( '[' ) ) return this.nest( false, () => this.items( token ) )

			if( this.is( '(' ) ) {
				this.next()
				const value = this.nest( false, () => this.expr() )
				this.expect( ')' )
				return value
			}

			return this.fail( token, 'Expected expression' )
		}

		items( token: $wire_lex_token ): $wire_ast_expr {
			this.next()

			if( this.is( ':' ) ) {
				this.next()
				this.expect( ']' )
				return { kind: 'dict', entries: [], span: token.span }
			}

			const items = [] as $wire_ast_expr[]
			const entries = [] as { key: $wire_ast_expr, value: $wire_ast_expr }[]
			while( !this.is( ']' ) ) {
				if( this.is( '...' ) ) {
					const mark = this.next()
					items.push({ kind: 'spread', value: this.expr(), span: mark.span })
				} else {
					const item = this.expr()
					if( this.is( ':' ) && !items.length ) {
						this.next()
						entries.push({ key: item, value: this.expr() })
						while( this.is( ',' ) ) {
							this.next()
							if( this.is( ']' ) ) break
							const key = this.expr()
							this.expect( ':' )
							entries.push({ key, value: this.expr() })
						}
						this.expect( ']' )
						return { kind: 'dict', entries, span: token.span }
					}
					items.push( item )
				}
				if( !this.is( ']' ) ) this.expect( ',' )
			}
			this.expect( ']' )
			return { kind: 'list', items, span: token.span }
		}

		entries() {
			const entries = [] as $wire_ast_entry[]
			this.expect( '{' )

			while( !this.is( '}' ) ) {
				const name = this.is( '<=', 1 ) || this.is( ':', 1 ) ? this.name() : this.value_name()

				if( this.is( '<=' ) ) {
					this.next()
					entries.push({ kind: 'bind', name: name.text, value: this.expr(), span: name.span })
				} else if( this.is( ':' ) ) {
					this.next()
					entries.push({ kind: 'field', name: name.text, value: this.expr(), span: name.span })
				} else {
					entries.push({ kind: 'short', name: name.text, value: null, span: name.span })
				}

				this.skip( ',' )
			}

			this.expect( '}' )
			return entries
		}

		text( token: $wire_lex_token ) {
			const raw = token.text
			const parts = [] as ( string | $wire_ast_expr )[]
			const at = ( index: number, length = 1 ) => ({ ...token, span: token.span.span( token.span.row, token.span.col + 1 + index, length ) })

			let chunk = ''
			let index = 0

			while( index < raw.length ) {
				const char = raw[ index ]

				if( char === '\\' ) {
					const escaped = escapes[ raw[ index + 1 ] ]
					if( escaped === undefined ) this.fail( at( index, 2 ), 'Unknown escape' )
					chunk += escaped
					index += 2
					continue
				}

				if( char === '{' ) {
					const end = close( raw, index )
					if( end < 0 ) this.fail( at( index ), 'Unclosed {' )
					if( chunk ) parts.push( chunk )
					chunk = ''

					const inner = raw.slice( index + 1, end )
					const origin = token.span.span( token.span.row, token.span.col + 2 + index, inner.length )
					const sub = new Parser( $wire_lex( inner, origin ), this.lines )
					parts.push( sub.expr() )
					if( sub.peek().kind !== 'end' ) sub.fail( sub.peek(), 'Expected }' )

					index = end + 1
					continue
				}

				if( char === '}' ) this.fail( at( index ), 'Unescaped }' )

				chunk += char
				index += 1
			}

			if( chunk ) parts.push( chunk )
			return parts
		}

	}

	export function $wire_parse( source: string, uri = '?' ) {
		const origin = $mol_span.begin( uri, source )
		const parser = new Parser( $wire_lex( source, origin ), source.split( '\n' ) )
		return parser.module( uri )
	}

}

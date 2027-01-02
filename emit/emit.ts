namespace $ {

	type Type = $wire_check_type
	type Expr = $wire_ast_expr
	type Member = $wire_ast_member
	type Owner = Extract< $wire_ast_decl, { kind: 'object' } >
	type Shape = Extract< $wire_ast_decl, { kind: 'record' } >
	type Field = Extract< Expr, { kind: 'field' } >
	type Call = Extract< Expr, { kind: 'call' } >

	type Param = { c: string, type: Type }

	type Ctx = {
		lines: string[]
		params: Map< string, Param >
		owner: Owner
		member?: Member
	}

	type Spot = { expr: Expr, path: string[] }

	const kinds: { [ kind: string ]: string } = {
		int: 'WIRE_INT',
		float: 'WIRE_FLOAT',
		bool: 'WIRE_BOOL',
		text: 'WIRE_TEXT',
		list: 'WIRE_LIST',
		dict: 'WIRE_DICT',
		maybe: 'WIRE_MAYBE',
		record: 'WIRE_RECORD',
		object: 'WIRE_OBJECT',
		void: 'WIRE_VOID',
		never: 'WIRE_VOID',
	}

	const text_fields: { [ op: string ]: Type } = {
		size: { kind: 'int' },
		trim: { kind: 'text' },
		chars: { kind: 'list', item: { kind: 'text' } },
		bytes: { kind: 'list', item: { kind: 'int' } },
		int: { kind: 'maybe', item: { kind: 'int' } },
		float: { kind: 'maybe', item: { kind: 'float' } },
	}

	function cstr( text: string ) {
		let out = '"'
		for( const byte of new TextEncoder().encode( text ) ) {
			const char = String.fromCharCode( byte )
			if( byte >= 0x20 && byte < 0x7f && char !== '"' && char !== '\\' && char !== '?' ) out += char
			else out += '\\' + byte.toString( 8 ).padStart( 3, '0' )
		}
		return out + '"'
	}

	function bytes( text: string ) {
		return new TextEncoder().encode( text ).length
	}

	function key( type: Type ): string {
		switch( type.kind ) {
			case 'list': return `list(${ key( type.item ) })`
			case 'maybe': return `maybe(${ key( type.item ) })`
			case 'dict': return `dict(${ key( type.key ) },${ key( type.item ) })`
			case 'record': return type.name
			case 'object': return type.name
			case 'method': return `${ type.owner }.${ type.member }`
			default: return type.kind
		}
	}

	export class $wire_emit {

		temps = 0

		unwrapped = new Map< Expr, string >()

		sites = 0

		places = 0

		type_names = new Map< string, string >()

		type_decls = [] as string[]

		type_defs = [] as string[]

		protos = [] as string[]

		descriptors = [] as string[]

		bodies = [] as string[]

		slots = new Map< Member, number >()

		binds = new Map< Member, number >()

		constructor( readonly check: $wire_check ) {}

		c( fqn: string ) {
			return fqn.slice( 1 )
		}

		decl( name: string ) {
			return this.check.decls.get( name )!
		}

		member( owner: string, name: string ) {
			const decl = this.decl( owner ) as Owner
			return { decl, member: decl.members.find( member => member.name === name )! }
		}

		descriptor_of( owner: string, name: string ) {
			return `&M_${ this.c( owner ) }__${ name }`
		}

		type( type: Type ): string {
			if( type.kind === 'none' ) return this.type({ kind: 'maybe', item: { kind: 'void' } })

			const id = key( type )
			const known = this.type_names.get( id )
			if( known ) return `&${ known }`

			const name = `T${ this.type_names.size }`
			this.type_names.set( id, name )
			this.type_decls.push( `static const wire_type ${ name };` )

			if( type.kind === 'list' || type.kind === 'maybe' ) {
				const item = this.type( type.item )
				this.type_defs.push( `static const wire_type ${ name } = { ${ kinds[ type.kind ] }, ${ item }, 0, NULL };` )
			} else if( type.kind === 'dict' ) {
				const item = this.type( type.item )
				this.type_defs.push( `static const wire_type* const ${ name }_fields[] = { ${ this.type( type.key ) } };` )
				this.type_defs.push( `static const wire_type ${ name } = { WIRE_DICT, ${ item }, 1, ${ name }_fields };` )
			} else if( type.kind === 'record' ) {
				const shape = this.decl( type.name ) as Shape
				const fields = shape.fields.map( field => this.type( this.check.type( field.type ) ) )
				this.type_defs.push( `static const wire_type* const ${ name }_fields[] = { ${ fields.join( ', ' ) } };` )
				this.type_defs.push( `static const wire_type ${ name } = { WIRE_RECORD, NULL, ${ fields.length }, ${ name }_fields };` )
			} else {
				this.type_defs.push( `static const wire_type ${ name } = { ${ kinds[ type.kind ] }, NULL, 0, NULL };` )
			}

			return `&${ name }`
		}

		temp() {
			return `t${ ++this.temps }`
		}

		of( expr: Expr ) {
			return this.check.types.get( expr )!
		}

		coerce( ctx: Ctx, name: string, from: Type, to: Type ) {
			if( to.kind !== 'maybe' ) return name
			if( [ 'maybe', 'none', 'never', 'error' ].includes( from.kind ) ) return name
			const out = this.temp()
			ctx.lines.push( `wire_val ${ out } = wire_some_new( ${ this.type( to ) }, ${ name } );` )
			return out
		}

		unite( left: Type, right: Type ): Type {
			if( left.kind === 'never' ) return right
			if( right.kind === 'never' ) return left
			if( left.kind === 'none' ) return right.kind === 'maybe' || right.kind === 'none' ? right : { kind: 'maybe', item: right }
			if( right.kind === 'none' ) return this.unite( right, left )
			if( right.kind === 'maybe' && left.kind !== 'maybe' ) return right
			if( left.kind === 'list' && right.kind === 'list' ) return { kind: 'list', item: this.unite( left.item, right.item ) }
			if( left.kind === 'dict' && right.kind === 'dict' ) return { kind: 'dict', key: this.unite( left.key, right.key ), item: this.unite( left.item, right.item ) }
			return left
		}

		block( ctx: Ctx, task: ()=> void ) {
			return this.capture( ctx, task ).map( line => '\t' + line )
		}

		capture( ctx: Ctx, task: ()=> void ) {
			const outer = ctx.lines
			ctx.lines = []
			task()
			const inner = ctx.lines
			ctx.lines = outer
			return inner
		}

		mark( span: $mol_span ) {
			return `#line ${ span.row } ${ cstr( span.uri ) }`
		}

		marked( lines: string[], mark: string ) {
			return lines.flatMap( line => [ mark, line ] )
		}

		members( owner: Owner ) {
			let atoms = 0
			let maps = 0
			let binds = 0

			for( const member of owner.members ) {
				if( member.kind === 'action' || member.kind === 'foreign' ) continue
				if( member.kind === 'abstract' ) this.binds.set( member, binds++ )
				if( this.check.keys( member ).length ) this.slots.set( member, maps++ )
				else this.slots.set( member, atoms++ )
			}

			return { atoms, maps, binds }
		}

		native( type: Type ) {
			switch( type.kind ) {
				case 'int': return 'int64_t'
				case 'float': return 'double'
				case 'bool': return 'bool'
				case 'text': return 'const char*'
				default: return 'void'
			}
		}

		foreign( owner: Owner, member: Extract< Member, { kind: 'foreign' } > ) {
			const params = member.params.map( param => {
				const type = this.check.type( param.type )
				return type.kind === 'text' ? 'const char*, int64_t' : type.kind === 'list' ? 'const int64_t*, int64_t' : this.native( type )
			} )
			this.protos.push( `${ this.native( this.check.value_type( owner, member ) ) } ${ this.c( owner.name ) }_${ member.name }( ${ params.length ? params.join( ', ' ) : 'void' } );` )
		}

		descriptor( owner: Owner, member: Exclude< Member, { kind: 'action' | 'foreign' } > ) {
			const name = `${ this.c( owner.name ) }__${ member.name }`
			const keys = this.check.keys( member )
			const type = this.type( this.check.value_type( owner, member ) )
			const solid = member.kind === 'memo' && member.solid

			let key_types = 'NULL'
			if( keys.length ) {
				key_types = `K_${ name }`
				this.descriptors.push( `static const wire_type* const ${ key_types }[] = { ${ keys.map( param => this.type( this.check.type( param.type ) ) ).join( ', ' ) } };` )
			}

			this.protos.push( `static void F_${ name }( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out );` )
			const pure = this.check.pure( member )
			this.descriptors.push( `static const wire_member M_${ name } = { ${ cstr( member.name ) }, ${ type }, ${ solid }, ${ keys.length }, ${ key_types }, F_${ name }, ${ this.slots.get( member ) }, ${ pure } };` )
		}

		memo( owner: Owner, member: Exclude< Member, { kind: 'action' | 'foreign' } > ) {
			const name = `${ this.c( owner.name ) }__${ member.name }`
			const ctx: Ctx = { lines: [], params: new Map, owner, member }

			if( member.kind === 'abstract' ) {
				ctx.lines.push( `self->binds[ ${ this.binds.get( member ) } ]( self, out );` )
			} else {
				const scope = this.check.scopes.get( member )!
				let index = 0

				for( const param of member.params ) {
					const type = scope.params.get( param.name )!
					if( !param.next ) {
						ctx.params.set( param.name, { c: `keys[ ${ index++ } ]`, type } )
						continue
					}
					const declared = this.check.type( param.type )
					ctx.lines.push( `wire_val p_next = { .box = NULL };` )
					if( declared.kind === 'maybe' ) ctx.lines.push( `if( next ) p_next = *next;` )
					else ctx.lines.push( `if( next ) p_next = wire_some_new( ${ this.type( type ) }, *next );` )
					ctx.params.set( param.name, { c: 'p_next', type } )
				}

				const result = this.expr( member.body, ctx )
				ctx.lines.push( `*out = ${ this.coerce( ctx, result, this.of( member.body ), this.check.value_type( owner, member ) ) };` )
			}

			const mark = this.mark( member.span )
			const content = this.marked( ctx.lines, member.kind === 'abstract' ? mark : this.mark( member.body.span ) )

			this.bodies.push( [
				mark,
				`static void F_${ name }( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out ) {`,
				`\t${ mark }`,
				`\t( void ) self; ( void ) keys; ( void ) next;`,
				... content.map( line => '\t' + line ),
				mark,
				`}`,
			].join( '\n' ) )
		}

		action( owner: Owner, member: Extract< Member, { kind: 'action' } > ) {
			const name = `${ this.c( owner.name ) }__${ member.name }`
			const ctx: Ctx = { lines: [], params: new Map, owner }
			const scope = this.check.scopes.get( member )!

			member.params.forEach( ( param, index ) => {
				ctx.params.set( param.name, { c: `args[ ${ index } ]`, type: scope.params.get( param.name )! } )
			} )

			for( const statement of member.body ) this.statement( statement, ctx )

			const mark = this.mark( member.span )

			this.protos.push( `static void A_${ name }( wire_obj* self, const wire_val* args );` )
			this.bodies.push( [
				mark,
				`static void A_${ name }( wire_obj* self, const wire_val* args ) {`,
				`\t${ mark }`,
				`\t( void ) self; ( void ) args;`,
				... ctx.lines.map( line => '\t' + line ),
				mark,
				`}`,
			].join( '\n' ) )
		}

		statement( statement: $wire_ast_stmt, ctx: Ctx ) {
			const mark = this.mark( statement.span )

			if( statement.kind !== 'if' ) {
				ctx.lines.push( ... this.marked( this.capture( ctx, ()=> this.expr( statement, ctx ) ), mark ) )
				return
			}

			ctx.lines.push( ... this.marked( this.capture( ctx, ()=> {
				ctx.lines.push( `if( ${ this.expr( statement.test, ctx ) }.b ) {` )
			} ), mark ) )
			ctx.lines.push( ... this.block( ctx, ()=> statement.then.forEach( item => this.statement( item, ctx ) ) ) )
			if( statement.else.length ) {
				ctx.lines.push( mark, `} else {` )
				ctx.lines.push( ... this.block( ctx, ()=> statement.else.forEach( item => this.statement( item, ctx ) ) ) )
			}
			ctx.lines.push( mark, `}` )
		}

		args( ctx: Ctx, args: Expr[], types: Type[] ) {
			const values = args.map( ( arg, index ) => this.coerce( ctx, this.expr( arg, ctx ), this.of( arg ), types[ index ] ) )
			if( !values.length ) return 'NULL'
			const array = this.temp()
			ctx.lines.push( `wire_val ${ array }[] = { ${ values.join( ', ' ) } };` )
			return array
		}

		fresh( expr: Expr ): boolean {
			switch( expr.kind ) {
				case 'list': case 'dict': return true
				case 'text': return expr.parts.some( part => typeof part !== 'string' )
				case 'binary': return expr.op === '+' && this.of( expr.left ).kind === 'text'
				case 'call': {
					if( expr.callee.kind !== 'field' || expr.callee.maybe ) return false
					const ref = this.check.refs.get( expr )!
					if( ref.kind === 'dict' ) return ref.op === 'set' || ref.op === 'drop'
					if( ref.kind === 'list' ) return [ 'map', 'sort', 'filter', 'drop', 'upsert' ].includes( ref.op )
					return false
				}
			}
			return false
		}

		spotted = new Map< Member, Map< string, Spot[] > >()

		spots( member: Member, name: string ) {
			let named = this.spotted.get( member )
			if( !named ) this.spotted.set( member, named = new Map )
			let found = named.get( name )
			if( found ) return found
			found = []
			named.set( name, found )

			const walk = ( expr: Expr, path: string[] ): void => {
				const kid = ( value: Expr, step: string ) => walk( value, [ ... path, step ] )
				switch( expr.kind ) {
					case 'name':
						if( expr.name === name && this.check.refs.get( expr )?.kind === 'param' ) found!.push({ expr, path })
						return
					case 'text': return expr.parts.forEach( ( part, index ) => typeof part === 'string' || kid( part, `k${ index }` ) )
					case 'list': return expr.items.forEach( ( item, index ) => kid( item, `k${ index }` ) )
					case 'spread': return kid( expr.value, 'k0' )
					case 'dict': return expr.entries.forEach( ( entry, index ) => {
						kid( entry.key, `k${ index }a` )
						kid( entry.value, `k${ index }b` )
					} )
					case 'make': return expr.entries.forEach( ( entry, index ) => {
						if( entry.kind !== 'short' ) return kid( entry.value!, `k${ index }` )
						if( entry.name === name ) found!.push({ expr: entry.value!, path: [ ... path, `k${ index }` ] })
					} )
					case 'call':
						if( expr.callee.kind === 'field' ) kid( expr.callee.target, 'k0' )
						return expr.args.forEach( ( arg, index ) => kid( arg, `k${ index + 1 }` ) )
					case 'field': return kid( expr.target, 'k0' )
					case 'unary': return kid( expr.value, 'k0' )
					case 'binary':
						kid( expr.left, 'k0' )
						return kid( expr.right, 'k1' )
					case 'cond':
						kid( expr.test, 'c' )
						kid( expr.then, 't' )
						return kid( expr.else, 'e' )
				}
			}

			if( member.kind === 'memo' ) walk( member.body, [] )
			return found
		}

		apart( mine: string[], other: string[] ) {
			for( let index = 0; index < mine.length && index < other.length; ++index ) {
				if( mine[ index ] === other[ index ] ) continue
				return [ 't', 'e' ].includes( mine[ index ] ) && [ 'c', 't', 'e' ].includes( other[ index ] )
			}
			return false
		}

		own( expr: Expr, ctx: Ctx, c: string ) {
			if( this.unwrapped.has( expr ) ) return ''
			if( this.fresh( expr ) ) return 'true'
			if( expr.kind !== 'name' || !ctx.member || !this.check.pure( ctx.member ) ) return ''
			if( this.check.refs.get( expr )?.kind !== 'param' ) return ''
			const spots = this.spots( ctx.member, expr.name )
			const mine = spots.find( spot => spot.expr === expr )
			if( !mine ) return ''
			if( !spots.every( spot => spot === mine || this.apart( mine.path, spot.path ) ) ) return ''
			return `wire_mine( ${ c } )`
		}

		target( ctx: Ctx, callee: Expr ) {
			if( callee.kind === 'field' ) return `${ this.expr( callee.target, ctx ) }.obj`
			return 'self'
		}

		expr( expr: Expr, ctx: Ctx ): string {
			const known = this.unwrapped.get( expr )
			if( known ) return known

			const type = this.of( expr )
			const out = this.temp()
			const push = ( line: string )=> ctx.lines.push( line )

			switch( expr.kind ) {

				case 'number':
					push( `wire_val ${ out } = { .${ expr.float ? 'f' : 'i' } = ${ expr.value } };` )
					return out

				case 'bool':
					push( `wire_val ${ out } = { .b = ${ expr.value } };` )
					return out

				case 'none':
					push( `wire_val ${ out } = { .box = NULL };` )
					return out

				case 'text': {
					if( expr.parts.every( part => typeof part === 'string' ) ) {
						const text = ( expr.parts as string[] ).join( '' )
						push( `wire_val ${ out } = wire_text_lit( ${ cstr( text ) }, ${ bytes( text ) } );` )
						return out
					}
					const values = expr.parts.map( part => typeof part === 'string' ? null : this.expr( part, ctx ) )
					const buf = this.temp()
					push( `wire_buf ${ buf } = { 0 };` )
					expr.parts.forEach( ( part, index ) => {
						if( typeof part === 'string' ) {
							push( `wire_buf_lit( &${ buf }, ${ cstr( part ) }, ${ bytes( part ) } );` )
							return
						}
						const kind = this.of( part ).kind
						if( kind === 'text' ) push( `wire_buf_text( &${ buf }, ${ values[ index ] } );` )
						else push( `wire_buf_${ kind }( &${ buf }, ${ values[ index ] }.${ kind === 'int' ? 'i' : kind === 'float' ? 'f' : 'b' } );` )
					} )
					push( `wire_val ${ out } = wire_buf_done( &${ buf } );` )
					return out
				}

				case 'name': {
					const ref = this.check.refs.get( expr )!
					if( ref.kind === 'param' ) {
						push( `wire_val ${ out } = ${ ctx.params.get( expr.name )!.c };` )
						return out
					}
					if( ref.kind === 'self' ) {
						push( `wire_val ${ out } = { .obj = self };` )
						return out
					}
					const member = ref as { owner: string, member: string }
					push( `wire_val ${ out } = wire_read( self, ${ this.descriptor_of( member.owner, member.member ) }, NULL, NULL );` )
					return out
				}

				case 'field': {
					const target = this.expr( expr.target, ctx )
					if( !expr.maybe ) return this.access( ctx, expr, target )

					push( `wire_val ${ out } = { .box = NULL };` )
					push( `if( ${ target }.box ) {` )
					ctx.lines.push( ... this.block( ctx, ()=> {
						const inner = this.temp()
						push( `wire_val ${ inner } = ( ( wire_some* ) ${ target }.box )->value;` )
						const value = this.access( ctx, expr, inner )
						push( `${ out } = ${ this.coerce( ctx, value, this.field_type( expr ), type ) };` )
					} ) )
					push( `}` )
					return out
				}

				case 'call': return this.call( expr, ctx, out )

				case 'make': return this.make( expr, ctx, out )

				case 'list': {
					const builder = this.temp()
					const item = ( type as { item: Type } ).item
					push( `wire_list_builder ${ builder };` )
					push( `wire_list_begin( &${ builder }, ${ this.type( type ) } );` )
					for( const entry of expr.items ) {
						if( entry.kind === 'spread' ) {
							push( `wire_list_add_all( &${ builder }, ${ this.expr( entry.value, ctx ) } );` )
							continue
						}
						const value = this.coerce( ctx, this.expr( entry, ctx ), this.of( entry ), item )
						push( `wire_list_add( &${ builder }, ${ value } );` )
					}
					push( `wire_val ${ out } = wire_list_end( &${ builder } );` )
					return out
				}

				case 'dict': {
					const dict = type as Extract< Type, { kind: 'dict' } >
					const pairs = [] as string[]
					for( const entry of expr.entries ) {
						pairs.push( this.coerce( ctx, this.expr( entry.key, ctx ), this.of( entry.key ), dict.key ) )
						pairs.push( this.coerce( ctx, this.expr( entry.value, ctx ), this.of( entry.value ), dict.item ) )
					}
					const array = this.temp()
					if( pairs.length ) push( `wire_val ${ array }[] = { ${ pairs.join( ', ' ) } };` )
					push( `wire_val ${ out } = wire_dict_new( ${ this.type( type ) }, ${ pairs.length ? array : 'NULL' }, ${ expr.entries.length } );` )
					return out
				}

				case 'unary': {
					const value = this.expr( expr.value, ctx )
					if( expr.op === '!' ) push( `wire_val ${ out } = { .b = !${ value }.b };` )
					else if( type.kind === 'float' ) push( `wire_val ${ out } = { .f = -${ value }.f };` )
					else push( `wire_val ${ out } = { .i = -${ value }.i };` )
					return out
				}

				case 'binary': return this.binary( expr, ctx, out )

				case 'cond': {
					const test = this.expr( expr.test, ctx )
					push( `wire_val ${ out };` )
					push( `if( ${ test }.b ) {` )
					ctx.lines.push( ... this.block( ctx, ()=> {
						push( `${ out } = ${ this.coerce( ctx, this.expr( expr.then, ctx ), this.of( expr.then ), type ) };` )
					} ) )
					push( `} else {` )
					ctx.lines.push( ... this.block( ctx, ()=> {
						push( `${ out } = ${ this.coerce( ctx, this.expr( expr.else, ctx ), this.of( expr.else ), type ) };` )
					} ) )
					push( `}` )
					return out
				}

				case 'spread': throw new Error( 'Spread outside list' )

			}
		}

		field_type( expr: Field ): Type {
			const ref = this.check.refs.get( expr )!
			if( ref.kind === 'member' ) {
				const { decl, member } = this.member( ref.owner, ref.member )
				return this.check.value_type( decl, member )
			}
			if( ref.kind === 'field' ) {
				const shape = this.decl( ref.record ) as Shape
				return this.check.type( shape.fields[ ref.index ].type )
			}
			if( ref.kind === 'text' ) return text_fields[ ref.op ]
			if( ref.kind === 'dict' ) {
				const target = this.of( expr.target )
				const dict = ( target.kind === 'maybe' ? target.item : target ) as Extract< Type, { kind: 'dict' } >
				return ref.op === 'size' ? { kind: 'int' } : { kind: 'list', item: dict.key }
			}
			if( ( ref as { op: string } ).op === 'size' ) return { kind: 'int' }
			const target = this.of( expr.target )
			const list = ( target.kind === 'maybe' ? target.item : target ) as { item: Type }
			return list.item.kind === 'never' ? { kind: 'int' } : list.item
		}

		access( ctx: Ctx, expr: Field, target: string ): string {
			const ref = this.check.refs.get( expr )!
			const out = this.temp()

			if( ref.kind === 'member' ) {
				ctx.lines.push( `wire_val ${ out } = wire_read( ${ target }.obj, ${ this.descriptor_of( ref.owner, ref.member ) }, NULL, NULL );` )
			} else if( ref.kind === 'field' ) {
				ctx.lines.push( `wire_val ${ out } = wire_record_get( ${ target }, ${ ref.index } );` )
			} else if( ref.kind === 'text' ) {
				const type = this.type( text_fields[ ref.op ] )
				switch( ref.op ) {
					case 'size': ctx.lines.push( `wire_val ${ out } = { .i = wire_text_size( ${ target } ) };` ); break
					case 'trim': ctx.lines.push( `wire_val ${ out } = wire_text_trim( ${ target } );` ); break
					default: ctx.lines.push( `wire_val ${ out } = wire_text_${ ref.op }( ${ type }, ${ target } );` )
				}
			} else if( ref.kind === 'dict' ) {
				if( ref.op === 'size' ) ctx.lines.push( `wire_val ${ out } = { .i = wire_dict_size( ${ target } ) };` )
				else ctx.lines.push( `wire_val ${ out } = wire_dict_keys( ${ this.type( this.field_type( expr ) ) }, ${ target } );` )
			} else if( ref.kind === 'list' && ref.op === 'size' ) {
				ctx.lines.push( `wire_val ${ out } = { .i = wire_list_size( ${ target } ) };` )
			} else {
				ctx.lines.push( `wire_val ${ out } = wire_list_sum( ${ target } );` )
			}

			return out
		}

		method( ctx: Ctx, arg: Expr ) {
			const ref = this.check.refs.get( arg ) as { owner: string, member: string }
			const owner = arg.kind === 'field' ? `${ this.expr( arg.target, ctx ) }.obj` : 'self'
			const { decl, member } = this.member( ref.owner, ref.member )
			const value = this.check.value_type( decl, member )
			const scan = this.check.pure( member ) && [ 'int', 'bool', 'object' ].includes( value.kind ) ? `F_${ this.c( decl.name ) }__${ member.name }, ${ { int: 'WIRE_INT', bool: 'WIRE_BOOL', object: 'WIRE_OBJECT' }[ value.kind as 'int' ] }` : ''
			return { owner, descriptor: this.descriptor_of( decl.name, member.name ), value, scan }
		}

		effect( ctx: Ctx, task: ()=> void ) {
			ctx.lines.push( `if( wire_effect( ${ ++this.places } ) ) {` )
			ctx.lines.push( ... this.block( ctx, task ) )
			ctx.lines.push( `}` )
		}

		maybe_call( expr: Call, callee: Field, ctx: Ctx, out: string ): string {
			const push = ( line: string )=> ctx.lines.push( line )
			const target = this.expr( callee.target, ctx )
			const plain = this.check.plain.get( expr )!
			const wrapped = this.of( expr )

			push( `wire_val ${ out } = { .box = NULL };` )
			push( `if( ${ target }.box ) {` )
			ctx.lines.push( ... this.block( ctx, ()=> {
				const inner = this.temp()
				push( `wire_val ${ inner } = ( ( wire_some* ) ${ target }.box )->value;` )
				this.unwrapped.set( callee.target, inner )
				this.check.types.set( expr, plain )
				const value = this.call( expr, ctx, this.temp() )
				this.check.types.set( expr, wrapped )
				this.unwrapped.delete( callee.target )
				push( `${ out } = ${ this.coerce( ctx, value, plain, wrapped ) };` )
			} ) )
			push( `}` )
			return out
		}

		call( expr: Call, ctx: Ctx, out: string ): string {
			const ref = this.check.refs.get( expr )!
			const push = ( line: string )=> ctx.lines.push( line )

			if( expr.callee.kind === 'field' && expr.callee.maybe && !this.unwrapped.has( expr.callee.target ) ) {
				return this.maybe_call( expr, expr.callee, ctx, out )
			}

			if( ref.kind === 'assert' ) {
				const value = this.expr( expr.args[0], ctx )
				const where = cstr( `${ expr.span.uri }:${ expr.span.row }:${ expr.span.col }` )
				this.effect( ctx, ()=> push( `wire_assert( ${ value }.b, ${ where } );` ) )
				return ''
			}

			if( ref.kind === 'fail' ) {
				const reason = this.expr( expr.args[0], ctx )
				const where = cstr( `${ expr.callee.span.uri }:${ expr.callee.span.row }:${ expr.callee.span.col }` )
				push( `wire_fail( ${ reason }, ${ where } );` )
				push( `wire_val ${ out } = { .box = NULL };` )
				return out
			}

			if( ref.kind === 'failed' ) {
				const trap = this.temp()
				push( `wire_val ${ out } = { .box = NULL };` )
				push( `wire_trap ${ trap };` )
				push( `wire_trap_begin( &${ trap } );` )
				push( `if( WIRE_SETJMP( ${ trap }.frame.jump ) == 0 ) {` )
				ctx.lines.push( ... this.block( ctx, ()=> {
					this.expr( expr.args[0], ctx )
					push( `wire_trap_end( &${ trap } );` )
				} ) )
				push( `} else ${ out } = wire_trap_catch( &${ trap }, ${ this.type( this.of( expr ) ) } );` )
				return out
			}

			if( ref.kind === 'print' || ref.kind === 'warn' ) {
				const value = this.expr( expr.args[0], ctx )
				this.effect( ctx, ()=> push( `wire_${ ref.kind }( ${ value } );` ) )
				return ''
			}

			if( ref.kind === 'after' ) {
				const arg = expr.args[0]
				const owner = arg.kind === 'field' ? `${ this.expr( arg.target, ctx ) }.obj` : 'self'
				this.effect( ctx, ()=> push( `wire_after( ${ owner }, A_${ this.c( ref.owner ) }__${ ref.member } );` ) )
				return ''
			}

			if( ref.kind === 'file' || ref.kind === 'dir' ) {
				push( `wire_val ${ out } = wire_${ ref.kind }( ${ this.expr( expr.args[0], ctx ) } );` )
				return out
			}

			if( ref.kind === 'write' || ref.kind === 'exec' || ref.kind === 'serve' || ref.kind === 'exit' || ref.kind === 'respond' ) {
				const args = expr.args.map( ( arg, index ) => this.expr( arg, ctx ) + ( ref.kind === 'serve' || ref.kind === 'exit' || ref.kind === 'respond' && index < 2 ? '.i' : '' ) )
				const field = ref.kind === 'exec' ? 'i' : 'b'
				push( `wire_val ${ out };` )
				push( `if( wire_effect( ${ ++this.places } ) ) {` )
				push( `\t${ out }.${ field } = wire_${ ref.kind }( ${ args.join( ', ' ) } );` )
				push( `\twire_result_set( ${ out }.${ field } );` )
				push( `} else ${ out }.${ field } = wire_result_get();` )
				return out
			}

			if( ref.kind === 'request' ) {
				const index = this.expr( expr.args[0], ctx )
				push( `wire_val ${ out } = wire_request_${ ref.field }( ${ index }.i );` )
				return out
			}

			if( ref.kind === 'stdin' || ref.kind === 'arg' ) {
				const index = this.expr( expr.args[0], ctx )
				push( `wire_val ${ out } = wire_${ ref.kind }( ${ index }.i );` )
				return out
			}

			if( ref.kind === 'list' ) return this.list_call( expr, ref.op, ctx, out )

			if( ref.kind === 'dict' ) {
				const target = ( expr.callee as Field ).target
				const dict = this.expr( target, ctx )
				const type = this.of( expr )
				if( ref.op === 'get' ) {
					push( `wire_val ${ out } = wire_dict_get( ${ this.type( type ) }, ${ dict }, ${ this.expr( expr.args[0], ctx ) } );` )
					return out
				}
				const shape = type as Extract< Type, { kind: 'dict' } >
				const key = this.coerce( ctx, this.expr( expr.args[0], ctx ), this.of( expr.args[0] ), shape.key )
				const own = this.own( target, ctx, dict )
				if( ref.op === 'drop' ) {
					if( own ) push( `wire_val ${ out } = wire_dict_drop_own( ${ this.type( type ) }, ${ dict }, ${ key }, ${ own } );` )
					else push( `wire_val ${ out } = wire_dict_drop( ${ this.type( type ) }, ${ dict }, ${ key } );` )
					return out
				}
				const value = this.coerce( ctx, this.expr( expr.args[1], ctx ), this.of( expr.args[1] ), shape.item )
				if( own ) push( `wire_val ${ out } = wire_dict_set_own( ${ this.type( type ) }, ${ dict }, ${ key }, ${ value }, ${ own } );` )
				else push( `wire_val ${ out } = wire_dict_set( ${ this.type( type ) }, ${ dict }, ${ key }, ${ value } );` )
				return out
			}

			if( ref.kind === 'text' ) {
				const text = this.expr( ( expr.callee as Field ).target, ctx )
				const args = expr.args.map( arg => this.expr( arg, ctx ) )
				const type = this.type( this.of( expr ) )
				switch( ref.op ) {
					case 'slice': push( `wire_val ${ out } = wire_text_slice( ${ text }, ${ args[0] }.i, ${ args[1] }.i );` ); break
					case 'find': push( `wire_val ${ out } = wire_text_find( ${ type }, ${ text }, ${ args[0] } );` ); break
					case 'split': push( `wire_val ${ out } = wire_text_split( ${ type }, ${ text }, ${ args[0] } );` ); break
				}
				return out
			}

			if( ref.kind === 'foreign' ) {
				const { decl, member } = this.member( ref.owner, ref.member )
				const foreign = member as Extract< Member, { kind: 'foreign' } >
				const values = foreign.params.map( ( param, index ) => {
					const type = this.check.type( param.type )
					const value = this.coerce( ctx, this.expr( expr.args[ index ], ctx ), this.of( expr.args[ index ] ), type )
					return type.kind === 'text' ? `WIRE_TEXT_C( ${ value } )` : type.kind === 'list' ? `WIRE_INTS_C( ${ value } )` : `${ value }.${ type.kind[0] }`
				} )
				const call = `${ this.c( decl.name ) }_${ member.name }(${ values.length ? ` ${ values.join( ', ' ) } ` : '' })`
				const result = this.check.value_type( decl, member )
				if( result.kind === 'void' ) {
					this.effect( ctx, ()=> push( `${ call };` ) )
					return ''
				}
				if( result.kind === 'text' && !foreign.effect ) {
					push( `wire_val ${ out } = wire_text_c( ${ call } );` )
					return out
				}
				if( result.kind === 'text' ) {
					push( `wire_val ${ out };` )
					push( `if( wire_effect( ${ ++this.places } ) ) {` )
					push( `\t${ out } = wire_text_c( ${ call } );` )
					push( `\twire_result_text_set( ${ out } );` )
					push( `} else ${ out } = wire_result_text_get();` )
					return out
				}
				const field = result.kind[0]
				if( !foreign.effect ) {
					push( `wire_val ${ out } = { .${ field } = ${ call } };` )
					return out
				}
				push( `wire_val ${ out } = { .i = 0 };` )
				push( `if( wire_effect( ${ ++this.places } ) ) {` )
				push( `\t${ out }.${ field } = ${ call };` )
				push( `\twire_result_set( ${ out }.i );` )
				push( `} else ${ out }.i = wire_result_get();` )
				return out
			}

			const invoke = ref as Extract< $wire_check_ref, { kind: 'invoke' } >
			const { decl, member } = this.member( invoke.owner, invoke.member )
			const owner = this.target( ctx, expr.callee )
			const params = ( member as Exclude< Member, { kind: 'abstract' } > ).params.map( param => this.check.type( param.type ) )

			if( invoke.mode === 'action' ) {
				const args = this.args( ctx, expr.args, params )
				push( `{ uint64_t wire_path = wire_call( ${ ++this.places } ); A_${ this.c( decl.name ) }__${ member.name }( ${ owner }, ${ args } ); wire_back( wire_path ); }` )
				return ''
			}

			const descriptor = this.descriptor_of( decl.name, member.name )
			const keys = this.check.keys( member ).length
			const args = this.args( ctx, expr.args.slice( 0, keys ), params.slice( 0, keys ) )

			if( invoke.mode === 'read' ) {
				push( `wire_val ${ out } = wire_read( ${ owner }, ${ descriptor }, ${ args }, NULL );` )
				return out
			}

			const next = this.coerce( ctx, this.expr( expr.args[ keys ], ctx ), this.of( expr.args[ keys ] ), params[ keys ] )
			push( `wire_val ${ out };` )
			push( `if( wire_effect( ${ ++this.places } ) ) ${ out } = wire_read( ${ owner }, ${ descriptor }, ${ args }, &${ next } );` )
			push( `else ${ out } = wire_read( ${ owner }, ${ descriptor }, ${ args }, NULL );` )
			return out
		}

		list_call( expr: Call, op: string, ctx: Ctx, out: string ) {
			const push = ( line: string )=> ctx.lines.push( line )
			const callee = expr.callee as Field
			const list = this.expr( callee.target, ctx )
			const type = this.of( expr )
			const own = [ 'drop', 'filter', 'upsert' ].includes( op ) ? this.own( callee.target, ctx, list ) : ''

			if( op === 'join' ) {
				push( `wire_val ${ out } = wire_list_join( ${ list }, ${ this.expr( expr.args[0], ctx ) } );` )
				return out
			}

			if( op === 'get' ) {
				push( `wire_val ${ out } = wire_list_get( ${ this.type( type ) }, ${ list }, ${ this.expr( expr.args[0], ctx ) }.i );` )
				return out
			}

			if( op === 'at' ) {
				const where = cstr( `${ callee.span.uri }:${ callee.span.row }:${ callee.span.col }` )
				push( `wire_val ${ out } = wire_list_item( ${ list }, ${ this.expr( expr.args[0], ctx ) }.i, ${ where } );` )
				return out
			}

			const fn = this.method( ctx, expr.args[0] )
			const head =`${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.descriptor }`
			const value_of = ( index: number, target: Type )=> this.coerce( ctx, this.expr( expr.args[ index ], ctx ), this.of( expr.args[ index ] ), target )

			switch( op ) {
				case 'map': push( `wire_val ${ out } = wire_list_map( ${ head } );` ); break
				case 'fold': push( `wire_val ${ out } = wire_list_fold( ${ head }, ${ value_of( 1, fn.value ) } );` ); break
				case 'sort': push( `wire_val ${ out } = wire_list_sort( ${ head } );` ); break
				case 'find': {
					const key = value_of( 1, fn.value )
					if( fn.scan ) push( `wire_val ${ out } = wire_list_find_pure( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ${ key } );` )
					else push( `wire_val ${ out } = wire_list_find( ${ head }, ${ key } );` )
					break
				}
				case 'drop': {
					const key = value_of( 1, fn.value )
					if( fn.scan && own ) push( `wire_val ${ out } = wire_list_drop_pure_own( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ${ key }, ${ own } );` )
					else if( fn.scan ) push( `wire_val ${ out } = wire_list_drop_pure( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ${ key } );` )
					else push( `wire_val ${ out } = wire_list_drop( ${ head }, ${ key } );` )
					break
				}
				case 'filter': {
					if( fn.scan && own ) push( `wire_val ${ out } = wire_list_drop_pure_own( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ( wire_val ){ .b = false }, ${ own } );` )
					else if( fn.scan ) push( `wire_val ${ out } = wire_list_drop_pure( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ( wire_val ){ .b = false } );` )
					else push( `wire_val ${ out } = wire_list_drop( ${ head }, ( wire_val ){ .b = false } );` )
					break
				}
				case 'any': case 'all': {
					const key = `( wire_val ){ .b = ${ op === 'all' ? 'false' : 'true' } }`
					const index = fn.scan ? `wire_scan( ${ list }, ${ fn.owner }, ${ fn.scan }, ${ key }, 0 )` : `wire_list_index( ${ list }, ${ fn.owner }, ${ fn.descriptor }, ${ key } )`
					push( `wire_val ${ out } = { .b = ${ index } ${ op === 'all' ? '<' : '>=' } 0 };` )
					break
				}
				case 'upsert': {
					const item = ( type as { item: Type } ).item
					const key = value_of( 1, fn.value )
					if( fn.scan && own ) push( `wire_val ${ out } = wire_list_upsert_pure_own( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ${ key }, ${ value_of( 2, item ) }, ${ own } );` )
					else if( fn.scan ) push( `wire_val ${ out } = wire_list_upsert_pure( ${ this.type( type ) }, ${ list }, ${ fn.owner }, ${ fn.scan }, ${ key }, ${ value_of( 2, item ) } );` )
					else push( `wire_val ${ out } = wire_list_upsert( ${ head }, ${ key }, ${ value_of( 2, item ) } );` )
					break
				}
			}

			return out
		}

		make( expr: Extract< Expr, { kind: 'make' } >, ctx: Ctx, out: string ): string {
			const decl = this.decl( expr.type )
			const push = ( line: string )=> ctx.lines.push( line )

			if( decl.kind === 'record' ) {
				const values = decl.fields.map( field => {
					const entry = expr.entries.find( entry => entry.name === field.name )!
					return this.coerce( ctx, this.expr( entry.value!, ctx ), this.of( entry.value! ), this.check.type( field.type ) )
				} )
				const fields = this.temp()
				push( `wire_val ${ fields }[] = { ${ values.join( ', ' ) } };` )
				push( `wire_val ${ out } = wire_record_new( ${ this.type({ kind: 'record', name: decl.name }) }, ${ fields } );` )
				return out
			}

			const obj = this.temp()
			push( `wire_obj* ${ obj } = wire_obj_new( &C_${ this.c( decl.name ) }, false );` )

			if( expr.entries.length ) {
				const params = [ ... ctx.params.values() ]
				let types = 'NULL'
				let values = 'NULL'
				if( params.length ) {
					types = `CT_${ this.sites + 1 }`
					values = this.temp()
					this.descriptors.push( `static const wire_type* const ${ types }[] = { ${ params.map( param => this.type( param.type ) ).join( ', ' ) } };` )
					push( `wire_val ${ values }[] = { ${ params.map( param => param.c ).join( ', ' ) } };` )
				}
				push( `wire_obj_capture( ${ obj }, self, ${ params.length }, ${ types }, ${ values } );` )

				for( const entry of expr.entries ) {
					const member = decl.members.find( member => member.name === entry.name )!
					push( `${ obj }->binds[ ${ this.binds.get( member ) } ] = ${ this.site( ctx, entry.value!, this.check.value_type( decl, member ) ) };` )
				}
			}

			push( `wire_val ${ out } = { .obj = ${ obj } };` )
			return out
		}

		site( outer: Ctx, value: Expr, type: Type ) {
			const name = `S_${ ++this.sites }`
			const ctx: Ctx = { lines: [], params: new Map, owner: outer.owner }

			let index = 0
			for( const [ param, info ] of outer.params ) {
				ctx.params.set( param, { c: `cap[ ${ index++ } ]`, type: info.type } )
			}

			ctx.lines.push( `*out = ${ this.coerce( ctx, this.expr( value, ctx ), this.of( value ), type ) };` )

			const mark = this.mark( value.span )

			this.protos.push( `static void ${ name }( wire_obj* child, wire_val* out );` )
			this.bodies.push( [
				mark,
				`static void ${ name }( wire_obj* child, wire_val* out ) {`,
				... this.marked( [
					`wire_obj* self = child->bind_owner;`,
					`const wire_val* cap = child->captured;`,
					`( void ) self; ( void ) cap;`,
					... ctx.lines,
				], mark ).map( line => '\t' + line ),
				mark,
				`}`,
			].join( '\n' ) )

			return name
		}

		binary( expr: Extract< Expr, { kind: 'binary' } >, ctx: Ctx, out: string ): string {
			const push = ( line: string )=> ctx.lines.push( line )
			const type = this.of( expr )
			const left_type = this.of( expr.left )

			if( expr.op === '??' ) {
				const left = this.expr( expr.left, ctx )
				push( `wire_val ${ out };` )
				push( `if( ${ left }.box ) {` )
				ctx.lines.push( ... this.block( ctx, ()=> {
					if( type.kind === 'maybe' ) push( `${ out } = ${ left };` )
					else push( `${ out } = ( ( wire_some* ) ${ left }.box )->value;` )
				} ) )
				push( `} else {` )
				ctx.lines.push( ... this.block( ctx, ()=> {
					push( `${ out } = ${ this.coerce( ctx, this.expr( expr.right, ctx ), this.of( expr.right ), type ) };` )
				} ) )
				push( `}` )
				return out
			}

			if( expr.op === '&&' || expr.op === '||' ) {
				const left = this.expr( expr.left, ctx )
				push( `wire_val ${ out } = ${ left };` )
				push( `if( ${ expr.op === '&&' ? '' : '!' }${ left }.b ) {` )
				ctx.lines.push( ... this.block( ctx, ()=> {
					push( `${ out } = ${ this.expr( expr.right, ctx ) };` )
				} ) )
				push( `}` )
				return out
			}

			const left = this.expr( expr.left, ctx )
			const right = this.expr( expr.right, ctx )
			const right_type = this.of( expr.right )
			const field = left_type.kind === 'float' ? 'f' : left_type.kind === 'bool' ? 'b' : 'i'

			switch( expr.op ) {

				case '+': case '-': case '*': case '/': case '%':
					if( left_type.kind === 'text' && this.own( expr.left, ctx, left ) ) push( `wire_val ${ out } = wire_text_cat_own( ${ left }, ${ right }, ${ this.own( expr.left, ctx, left ) } );` )
					else if( left_type.kind === 'text' ) push( `wire_val ${ out } = wire_text_cat( ${ left }, ${ right } );` )
					else if( expr.op === '%' && field === 'f' ) push( `wire_val ${ out } = { .f = fmod( ${ left }.f, ${ right }.f ) };` )
					else push( `wire_val ${ out } = { .${ field } = ${ left }.${ field } ${ expr.op } ${ right }.${ field } };` )
					return out

				case '<': case '<=': case '>': case '>=':
					if( left_type.kind === 'text' ) push( `wire_val ${ out } = { .b = wire_text_cmp( ${ left }, ${ right } ) ${ expr.op } 0 };` )
					else push( `wire_val ${ out } = { .b = ${ left }.${ field } ${ expr.op } ${ right }.${ field } };` )
					return out

				case '==': case '!=': {
					const united = this.unite( left_type, right_type )
					const a = this.coerce( ctx, left, left_type, united )
					const b = this.coerce( ctx, right, right_type, united )
					push( `wire_val ${ out } = { .b = ${ expr.op === '!=' ? '!' : '' }wire_eq( ${ this.type( united ) }, ${ a }, ${ b } ) };` )
					return out
				}

			}

			return out
		}

		program( mode: 'test' | 'native' = 'test', pack = '' ) {
			const objects = [ ... this.check.decls.values() ].filter( decl => decl.kind === 'object' ) as Owner[]
			const classes = [] as string[]

			for( const owner of objects ) {
				const { atoms, maps, binds } = this.members( owner )
				classes.push( `static const wire_class C_${ this.c( owner.name ) } = { ${ cstr( owner.name ) }, ${ atoms }, ${ maps }, ${ binds } };` )
			}

			for( const owner of objects ) {
				for( const member of owner.members ) {
					if( member.kind !== 'action' && member.kind !== 'foreign' ) this.descriptor( owner, member )
				}
			}

			for( const owner of objects ) {
				for( const member of owner.members ) {
					if( member.kind === 'action' ) this.action( owner, member )
					else if( member.kind === 'foreign' ) this.foreign( owner, member )
					else this.memo( owner, member )
				}
			}

			const tests = [] as string[]
			const mains = [] as string[]

			for( const module of this.check.modules ) {
				const test = /\.test\.wire$/.test( module.uri )
				const native = /\.native\.wire$/.test( module.uri ) && ( !pack || module.uri.replace( /\/[^/]*$/, '' ) === pack )
				for( const decl of module.decls ) {
					if( decl.kind !== 'object' ) continue
					for( const member of decl.members ) {
						if( member.kind !== 'action' || member.params.length ) continue
						const name = `${ this.c( decl.name ) }__${ member.name }`
						if( test ) tests.push( `\tfailed += wire_test( ${ cstr( `${ decl.name }.${ member.name }` ) }, &C_${ this.c( decl.name ) }, A_${ name } );` )
						if( native && member.name === 'main' ) mains.push( `\treturn wire_main( &C_${ this.c( decl.name ) }, A_${ name }, argc, argv );` )
					}
				}
			}

			if( mode === 'native' && mains.length > 1 ) $mol_fail( new Error( 'wire: more than one action main in .native.wire' ) )

			let main = [] as string[]
			if( mode === 'test' && tests.length ) main = [ 'int main( int argc, char** argv ) {', '\t( void ) argc; ( void ) argv;', '\tint failed = 0;', ... tests, '\treturn failed ? 1 : 0;', '}' ]
			if( mode === 'native' && mains.length ) main = [ 'int main( int argc, char** argv ) {', mains[0], '}' ]

			return [
				'#include <rt.h>',
				'#include <math.h>',
				'',
				... this.type_decls,
				... this.type_defs,
				'',
				... classes,
				'',
				... this.protos,
				'',
				... this.descriptors,
				'',
				... main,
				'',
				... this.bodies.flatMap( body => [ body, '' ] ),
			].join( '\n' )
		}

	}

}

namespace $ {

	const root = 'bog/wire/self/parse'

	function expected( source: string ) {
		try {
			return $bog_wire_ast_dump( $bog_wire_parse( source ) )
		} catch( error: any ) {
			return `error ${ error.span.row }:${ error.span.col } ${ error.reason }`
		}
	}

	function actual( path: string ) {
		const run = $node.child_process.spawnSync( `${ root }/-/native`, [], { input: path + '\n', encoding: 'utf8' } )
		$mol_assert_equal( run.status, 0 )
		return run.stdout.replace( /\n$/, '' )
	}

	function sample( name: string, source: string ) {
		const path = `${ root }/-/${ name }.txt`
		$node.fs.writeFileSync( path, source )
		return actual( path )
	}

	function sources( dir: string ): string[] {
		return $node.fs.readdirSync( dir, { withFileTypes: true } ).flatMap( entry => {
			const path = `${ dir }/${ entry.name }`
			if( entry.isDirectory() ) return entry.name === '-' || entry.name.startsWith( '-' ) ? [] : sources( path )
			return entry.name.endsWith( '.wire' ) ? [ path ] : []
		} )
	}

	function wrap( body: string ) {
		return `object $bog_wire_self_parse_t {\n\t${ body }\n}`
	}

	$mol_test({

		'native parser is built'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
		},

		'trees of all wire sources match ts parser'() {
			const files = sources( 'bog/wire' )
			$mol_assert_equal( files.length > 20, true )
			for( const file of files ) {
				$mol_assert_equal( actual( file ), expected( $node.fs.readFileSync( file, 'utf8' ) ) )
			}
		},

		'trees of own sources match ts parser'() {
			const files = sources( root )
			$mol_assert_equal( files.length, 2 )
			for( const file of files ) {
				$mol_assert_equal( actual( file ), expected( $node.fs.readFileSync( file, 'utf8' ) ) )
			}
		},

		'edge cases match ts parser'() {
			const cases = [
				'',
				'type $a {}',
				'type $a { x: int, y: list dict text int?? }',
				'object $a {}',
				wrap( 'e() { return a + b * c - d ?? e || f && g == h < i % j }' ),
				wrap( 'e() { return !a && -b * --c }' ),
				wrap( 'e() { return a == b ? c : d ? e : f }' ),
				wrap( 'e() { return cart.qty( sku, 1, )?.qty.type( ) }' ),
				wrap( 'e() { return [ 1, 2.50, 007, 1.0, ... xs, true, none, false ] }' ),
				wrap( 'e() { return [ "a": 1, "b": x ? 2 : 3, ] }' ),
				wrap( 'e() { return [:] }' ),
				wrap( 'e() { return [] }' ),
				wrap( 'e() { return ( ( a ) ) }' ),
				wrap( 'e() { return "{sku} x{qty + 1} = \\{sum\\}\\n\\t\\r\\"\\\\" }' ),
				wrap( 'e() { return "" }' ),
				wrap( 'e() { return "{a}" }' ),
				wrap( 'e() { return "a{ "b{ c }d" }e{ [ 1 ].size }" }' ),
				wrap( 'e() { return $x{ a, b: 1, c <= d e } }' ),
				wrap( 'e() { return $x() }' ),
				wrap( 'solid s( a: int, n?: list $x ): dict int text? { return n ?? [] }' ),
				wrap( 'x: $y' ),
				wrap( 'action a() {}' ),
				wrap( 'action a() {\n\t\tif x == $rec { print( "rec" ) }\n\t\tif ( a == $y{ f: 1 } ) { b() } else if c { d() } else { e() }\n\t\tif f( $y{ f } ) && [ $y{ f } ] != [] {}\n\t}' ),
				wrap( 'action a() {\n\t\tif x { b() } else {}\n\t\tif y {} else if z {} else {}\n\t}' ),
				wrap( 'sku' ),
				wrap( 'solid sku: text' ),
				wrap( 'total = 1' ),
				wrap( 'e() { return $y( 1 ) }' ),
				wrap( 'e( next?: int, a: int ) { return 1 }' ),
				wrap( 'e( a?: int, b?: int ) { return 1 }' ),
				wrap( 'e() { return "a{b c}" }' ),
				wrap( 'e() { return "a\\q" }' ),
				wrap( 'e() { return "a}" }' ),
				wrap( 'e() { return "a{b" }' ),
				wrap( 'e() { return "{}" }' ),
				wrap( 'e() { return "x{ a # b }" }' ),
				'thing $a {}',
				'type a {}',
				'object $a',
				wrap( 'action a() {\n\t\tok ? b() : none\n\t}' ),
				wrap( 'action a() {\n\t\t( ok ? b() : none )\n\t}' ),
				wrap( 'action a() {\n\t\telse { b() }\n\t}' ),
				wrap( 'action a() {\n\t\tif ok b()\n\t}' ),
				wrap( 'action a() {\n\t\tif x == $y { f: 1 } {}\n\t}' ),
				wrap( 'e() { return a.( b ) }' ),
				wrap( 'e() { return f( a b ) }' ),
				wrap( 'e() { return [ a b ] }' ),
				wrap( 'e() { return [ a: 1 b ] }' ),
				wrap( 'e() { return [ ...a, b: 1 ] }' ),
				wrap( 'e() { return [ : 1 ] }' ),
				wrap( 'e() { return a ? b }' ),
				wrap( 'e() { return return }' ),
				wrap( 'e() { 1 }' ),
				wrap( 'e() { return 1' ),
				wrap( 'e(): { return 1 }' ),
				wrap( 'e( a ) { return 1 }' ),
				wrap( 'e( a: int b: int ) { return 1 }' ),
				wrap( 'e() { return $x{ if } }' ),
				'type $a { type: int, if: text, solid: bool }',
				wrap( 'solid: int\n\taction: text\n\tsolid return( if: int, type?: int ) { return $x{ type, if: object.solid, else <= action } }\n\taction action() { solid( type ) }' ),
				wrap( 'e( if: int ) { return if }' ),
				wrap( 'e() { return $x{ none } }' ),
				'object $a { # }',
				'"unclosed',
			]
			cases.forEach( ( source, index ) => {
				$mol_assert_equal( sample( `case${ index }`, source ), expected( source ) )
			} )
		},

	})

}

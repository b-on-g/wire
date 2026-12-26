namespace $ {

	const root = 'bog/wire/self/check'

	function folder( path: string ) {
		return $node.fs.existsSync( path ) && $node.fs.statSync( path ).isDirectory()
	}

	function resolve( name: string ) {
		let path = name.replace( /_/g, '/' )
		while( path && !folder( path ) ) path = path.replace( /\/?[^/]*$/, '' )
		return path
	}

	function program( pack: string ) {
		const paths = [] as string[]
		const seen = new Set< string >()
		const queue = [ pack ]

		while( queue.length ) {
			const dir = queue.shift()!
			if( seen.has( dir ) || !folder( dir ) ) continue
			seen.add( dir )

			for( const name of $node.fs.readdirSync( dir ).sort() ) {
				if( !/^[a-z0-9].*\.wire$/i.test( name ) || /\.web\./.test( name ) ) continue
				const path = `${ dir }/${ name }`
				paths.push( path )
				const text = $node.fs.readFileSync( path, 'utf8' )
				for( const [ , fqn ] of text.replace( /"(\\.|[^"\\\n])*"/g, '""' ).matchAll( /\$([a-z][a-z0-9_]*)/gi ) ) {
					const found = resolve( fqn )
					if( found ) queue.push( found )
				}
			}
		}

		return paths
	}

	function packs( dir: string ): string[] {
		const entries = $node.fs.readdirSync( dir, { withFileTypes: true } )
		const own = entries.some( entry => entry.isFile() && entry.name.endsWith( '.wire' ) ) ? [ dir ] : []
		return [ ... own, ... entries.filter( entry => entry.isDirectory() && !/^[-.]/.test( entry.name ) && entry.name !== 'zed' ).flatMap( entry => packs( `${ dir }/${ entry.name }` ) ) ]
	}

	function expected( paths: string[] ) {
		const modules = paths.map( path => $bog_wire_parse( $node.fs.readFileSync( path, 'utf8' ), path ) )
		const check = new $bog_wire_check( modules )
		return check.errors.map( error => `${ error.span.uri }:${ error.span.row }:${ error.span.col } ${ error.reason }` )
	}

	function actual( paths: string[] ) {
		const run = $node.child_process.spawnSync( `${ root }/-/native`, [], { input: paths.join( '\n' ) + '\n', encoding: 'utf8' } )
		$mol_assert_equal( run.status, 0 )
		return run.stdout.replace( /\n$/, '' ).split( '\n' ).filter( Boolean )
	}

	function sample( name: string, ... files: string[][] ) {
		const paths = files.map( ( lines, index ) => {
			const path = `${ root }/-/${ name }_${ index }.wire`
			$node.fs.writeFileSync( path, lines.join( '\n' ) )
			return path
		} )
		const errors = expected( paths )
		$mol_assert_equal( errors.length > 0, true )
		$mol_assert_equal( actual( paths ), errors )
	}

	$mol_test({

		'native checker is built'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
		},

		'all packs check clean like ts checker'() {
			const all = packs( 'bog/wire' )
			$mol_assert_equal( all.length > 20, true )
			for( const pack of all ) {
				const paths = program( pack )
				$mol_assert_equal( expected( paths ), [] )
				$mol_assert_equal( actual( paths ), [] )
			}
		},

		'declaration errors match ts checker'() {
			sample( 'records', [
				'type $bog_wire_check_node {',
				'	kids: list $bog_wire_check_node',
				'	next: $bog_wire_check_node?',
				'	named: dict text $bog_wire_check_node',
				'}',
				'type $bog_wire_check_loop { self: $bog_wire_check_loop }',
				'type $bog_wire_check_a { b: $bog_wire_check_b }',
				'type $bog_wire_check_b { a: $bog_wire_check_a, kids: list $bog_wire_check_b }',
			] )
			sample( 'duplicates', [
				'object $bog_wire_check_x {',
				'	a() { return 1 }',
				'	a() { return 2 }',
				'}',
				'object $bog_wire_check_x {}',
			] )
			sample( 'fields', [
				'type $bog_wire_check_r {',
				'	a: int',
				'	a: text',
				'	b: list $bog_wire_check_missing?',
				'	c: dict float $bog_wire_check_gone',
				'	d: dict $bog_wire_check_nope int',
				'}',
			] )
			sample( 'params', [
				'object $bog_wire_check_x {',
				'	p: $bog_wire_check_none',
				'	q: dict bool int',
				'	m( a: int, a: text, b: list $bog_wire_check_none ): $bog_wire_check_z { return 1 }',
				'	action act( n: $bog_wire_check_w, n: int ) {',
				'	}',
				'}',
			] )
			sample( 'files', [
				'type $bog_wire_check_a { x: int }',
			], [
				'object $bog_wire_check_b {}',
				'type $bog_wire_check_a { y: $bog_wire_check_c }',
			] )
		},

	})

}

namespace $ {

	const root = 'wire/self/emit'

	type Mode = 'test' | 'native'

	function packs( dir: string ): string[] {
		const entries = $node.fs.readdirSync( dir, { withFileTypes: true } )
		const own = entries.some( entry => entry.isFile() && entry.name.endsWith( '.wire' ) ) ? [ dir ] : []
		return [ ... own, ... entries.filter( entry => entry.isDirectory() && !/^[-.]/.test( entry.name ) && entry.name !== 'zed' ).flatMap( entry => packs( `${ dir }/${ entry.name }` ) ) ]
	}

	function expected( pack: string, mode: Mode ) {
		const paths = $wire_cli_files( '.', pack, mode )
		const check = new $wire_check( paths.map( path => $wire_parse( $node.fs.readFileSync( path, 'utf8' ), path ) ) )
		$mol_assert_equal( check.errors.map( error => error.message ), [] )
		return new $wire_emit( check ).program( mode, pack )
	}

	function actual( binary: string, pack: string, mode: Mode ) {
		const paths = $wire_cli_files( '.', pack, mode )
		const run = $node.child_process.spawnSync( binary, [], { input: [ mode, pack, ... paths ].join( '\n' ) + '\n', encoding: 'utf8', maxBuffer: 1 << 30 } )
		$mol_assert_equal( run.status, 0 )
		return run.stdout.replace( /\n$/, '' )
	}

	function tests( pack: string, code: string ) {
		const dir = $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'wire_self_emit_' ) )
		$node.fs.writeFileSync( $node.path.join( dir, 'main.c' ), code )
		const natives = $wire_cli_natives( '.', $wire_cli_files( '.', pack, 'test' ), 'test' ).map( uri => $node.path.resolve( uri ) )
		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', '-std=c11', '-O1', '-o', 'test', 'main.c', `-I${ $node.path.resolve( 'wire/rt' ) }`, ... [ 'rt.c', 'hamt.c', 'posix/posix.c' ].map( file => $node.path.resolve( 'wire/rt', file ) ), ... natives ], { cwd: dir, encoding: 'utf8' } )
		$mol_assert_equal( cc.stderr, '' )
		const run = $node.child_process.spawnSync( './test', [], { cwd: dir, encoding: 'utf8', input: '' } )
		$node.fs.rmSync( dir, { recursive: true, force: true } )
		return { pack, status: run.status }
	}

	$mol_test({

		'native emitter is built'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
		},

		'all packs emit the same c as ts emitter'() {
			const all = packs( 'wire' )
			$mol_assert_equal( all.length > 20, true )
			for( const pack of all ) {
				for( const mode of [ 'native', 'test' ] as Mode[] ) {
					$mol_assert_equal( { pack, mode, code: actual( `${ root }/-/native`, pack, mode ) }, { pack, mode, code: expected( pack, mode ) } )
				}
			}
		},

		'c from native emitter passes tests of each pack'() {
			for( const pack of packs( 'wire' ) ) {
				const code = actual( `${ root }/-/native`, pack, 'test' )
				if( !/\nint main\(/.test( code ) ) continue
				$mol_assert_equal( tests( pack, code ), { pack, status: 0 } )
			}
		},

		'compiler built by itself emits the same c'() {
			$mol_assert_equal( $wire_cli([ 'bootstrap' ]), 0 )
			const self = `${ root }/-/wire/self/self`
			for( const pack of [ 'wire/shop', 'wire/self/check', root ] ) {
				$mol_assert_equal( actual( self, pack, 'native' ), expected( pack, 'native' ) )
			}
		},

	})

}

namespace $ {

	const wire = 'bog/wire/cmd/-/native'

	function packs( dir: string ): string[] {
		const entries = $node.fs.readdirSync( dir, { withFileTypes: true } )
		const own = entries.some( entry => entry.isFile() && entry.name.endsWith( '.wire' ) ) ? [ dir ] : []
		return [ ... own, ... entries.filter( entry => entry.isDirectory() && !/^[-.]/.test( entry.name ) && entry.name !== 'zed' ).flatMap( entry => packs( `${ dir }/${ entry.name }` ) ) ]
	}

	function expected( pack: string, mode: 'test' | 'native' ) {
		const paths = $bog_wire_cli_files( '.', pack, mode )
		const check = new $bog_wire_check( paths.map( path => $bog_wire_parse( $node.fs.readFileSync( path, 'utf8' ), path ) ) )
		return new $bog_wire_emit( check ).program( mode, pack )
	}

	function run( binary: string, ... args: string[] ) {
		const done = $node.child_process.spawnSync( binary, args, { encoding: 'utf8', maxBuffer: 1 << 30, input: '' } )
		return { status: done.status, stdout: done.stdout, stderr: done.stderr }
	}

	$mol_test({

		'wire is built once by ts cli'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', 'bog/wire/cmd' ]), 0 )
		},

		'wire prints the same c as ts cli for every pack'() {
			const all = packs( 'bog/wire' )
			$mol_assert_equal( all.length > 20, true )
			for( const pack of all ) {
				$mol_assert_equal( { pack, ... run( wire, 'c', pack ) }, { pack, status: 0, stdout: expected( pack, 'native' ), stderr: '' } )
			}
		},

		'wire tests every pack'() {
			for( const pack of packs( 'bog/wire' ) ) {
				if( !/\nint main\(/.test( expected( pack, 'test' ) ) ) continue
				$mol_assert_equal( { pack, status: run( wire, 'test', `${ pack }/` ).status }, { pack, status: 0 } )
			}
		},

		'wire builds and runs hello'() {
			$mol_assert_equal( run( wire, 'build', 'bog/wire/demonative/hello' ), { status: 0, stdout: 'bog/wire/demonative/hello/-/native\n', stderr: '' } )
			$mol_assert_equal( run( 'bog/wire/demonative/hello/-/native' ), { status: 0, stdout: 'Hello, World!\n', stderr: '' } )
		},

		'wire cross compiles with target'() {
			$mol_assert_equal( run( wire, 'build', '--target', 'x86_64-windows-gnu', 'bog/wire/demonative/hello' ).status, 0 )
			$mol_assert_equal( $node.fs.readFileSync( 'bog/wire/demonative/hello/-/native' ).subarray( 0, 2 ).toString( 'latin1' ), 'MZ' )
			$mol_assert_equal( run( wire, 'build', 'bog/wire/demonative/hello' ).status, 0 )
		},

		'wire exits with 1 and errors in stderr'() {
			const dir = 'bog/wire/cmd/-/broken'
			$node.fs.mkdirSync( dir, { recursive: true } )
			$node.fs.writeFileSync( `${ dir }/broken.wire`, 'object $bog_wire_cmd_broken {\n\n\tsum() {\n\t\treturn missing + 1\n\t}\n\n}\n' )
			$mol_assert_equal( run( wire, 'c', dir ), { status: 1, stdout: '', stderr: `${ dir }/broken.wire:4:10 Unknown missing\n` } )
			$node.fs.rmSync( dir, { recursive: true, force: true } )
		},

		'wire refuses module without main and unknown command'() {
			$mol_assert_equal( run( wire, 'build', 'bog/wire/demonative/sheet' ), { status: 1, stdout: '', stderr: 'no action main in bog/wire/demonative/sheet/*.native.wire\n' } )
			$mol_assert_equal( run( wire, 'make', 'bog/wire/demonative/sheet' ).status, 2 )
			$mol_assert_equal( run( wire ).status, 2 )
		},

		'wire built by itself prints the same c'() {
			const stage = $node.path.join( $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'bog_wire_cmd_' ) ), 'wire' )
			$node.fs.copyFileSync( wire, stage )
			$mol_assert_equal( run( stage, 'build', 'bog/wire/cmd' ).status, 0 )
			$mol_assert_equal( run( wire, 'c', 'bog/wire/cmd' ).stdout, run( stage, 'c', 'bog/wire/cmd' ).stdout )
			$node.fs.rmSync( $node.path.dirname( stage ), { recursive: true, force: true } )
		},

	})

}

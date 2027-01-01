namespace $ {

	const wire = 'wire/cmd/-/native'

	function packs( dir: string ): string[] {
		const entries = $node.fs.readdirSync( dir, { withFileTypes: true } )
		const own = entries.some( entry => entry.isFile() && entry.name.endsWith( '.wire' ) ) ? [ dir ] : []
		return [ ... own, ... entries.filter( entry => entry.isDirectory() && !/^[-.]/.test( entry.name ) && entry.name !== 'zed' ).flatMap( entry => packs( `${ dir }/${ entry.name }` ) ) ]
	}

	function expected( pack: string, mode: 'test' | 'native' ) {
		const paths = $wire_cli_files( '.', pack, mode )
		const check = new $wire_check( paths.map( path => $wire_parse( $node.fs.readFileSync( path, 'utf8' ), path ) ) )
		return new $wire_emit( check ).program( mode, pack )
	}

	function run( binary: string, ... args: string[] ) {
		const done = $node.child_process.spawnSync( binary, args, { encoding: 'utf8', maxBuffer: 1 << 30, input: '' } )
		return { status: done.status, stdout: done.stdout, stderr: done.stderr }
	}

	$mol_test({

		'wire is built once by ts cli'() {
			$mol_assert_equal( $wire_cli([ 'build', 'wire/cmd' ]), 0 )
		},

		'wire prints the same c as ts cli for every pack'() {
			const all = packs( 'wire' )
			$mol_assert_equal( all.length > 20, true )
			for( const pack of all ) {
				$mol_assert_equal( { pack, ... run( wire, 'c', pack ) }, { pack, status: 0, stdout: expected( pack, 'native' ), stderr: '' } )
			}
		},

		'wire tests every pack'() {
			for( const pack of packs( 'wire' ) ) {
				if( !/\nint main\(/.test( expected( pack, 'test' ) ) ) continue
				$mol_assert_equal( { pack, status: run( wire, 'test', `${ pack }/` ).status }, { pack, status: 0 } )
			}
		},

		'wire builds and runs hello'() {
			$mol_assert_equal( run( wire, 'build', 'wire/demonative/hello' ), { status: 0, stdout: 'wire/demonative/hello/-/native\n', stderr: '' } )
			$mol_assert_equal( run( 'wire/demonative/hello/-/native' ), { status: 0, stdout: 'Hello, World!\n', stderr: '' } )
		},

		'wire cross compiles with target'() {
			$mol_assert_equal( run( wire, 'build', '--target', 'x86_64-windows-gnu', 'wire/demonative/hello' ), { status: 0, stdout: 'wire/demonative/hello/-/x86_64-windows-gnu/native.exe\n', stderr: '' } )
			$mol_assert_equal( $node.fs.readFileSync( 'wire/demonative/hello/-/x86_64-windows-gnu/native.exe' ).subarray( 0, 2 ).toString( 'latin1' ), 'MZ' )
			$mol_assert_equal( run( 'wire/demonative/hello/-/native' ).stdout, 'Hello, World!\n' )
		},

		'wire links libraries and subsystem from pragmas of module c'() {
			$mol_assert_equal( run( wire, 'build', '--target', 'x86_64-windows-gnu', 'wire/ffi/gui' ), { status: 0, stdout: 'wire/ffi/gui/-/x86_64-windows-gnu/native.exe\n', stderr: '' } )
			const exe = $node.fs.readFileSync( 'wire/ffi/gui/-/x86_64-windows-gnu/native.exe' )
			$mol_assert_equal( exe.readUInt16LE( exe.readUInt32LE( 60 ) + 92 ), 2 )
			$mol_assert_equal( run( wire, 'build', 'wire/ffi/gui' ).status, 0 )
			$mol_assert_equal( run( 'wire/ffi/gui/-/native' ).stdout, '24\n' )
		},

		'wire exits with 1 and errors in stderr'() {
			const dir = 'wire/cmd/-/broken'
			$node.fs.mkdirSync( dir, { recursive: true } )
			$node.fs.writeFileSync( `${ dir }/broken.wire`, 'object $wire_cmd_broken {\n\n\tsum() {\n\t\treturn missing + 1\n\t}\n\n}\n' )
			$mol_assert_equal( run( wire, 'c', dir ), { status: 1, stdout: '', stderr: `${ dir }/broken.wire:4:10 Unknown missing\n` } )
			$node.fs.rmSync( dir, { recursive: true, force: true } )
		},

		'wire refuses module without main and unknown command'() {
			$mol_assert_equal( run( wire, 'build', 'wire/demonative/sheet' ), { status: 1, stdout: '', stderr: 'no action main in wire/demonative/sheet/*.native.wire\n' } )
			$mol_assert_equal( run( wire, 'make', 'wire/demonative/sheet' ).status, 2 )
			$mol_assert_equal( run( wire ).status, 2 )
		},

		'wire built by itself prints the same c'() {
			const stage = $node.path.join( $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'wire_cmd_' ) ), 'wire' )
			$node.fs.copyFileSync( wire, stage )
			$mol_assert_equal( run( stage, 'build', 'wire/cmd' ).status, 0 )
			$mol_assert_equal( run( wire, 'c', 'wire/cmd' ).stdout, run( stage, 'c', 'wire/cmd' ).stdout )
			$node.fs.rmSync( $node.path.dirname( stage ), { recursive: true, force: true } )
		},

	})

}

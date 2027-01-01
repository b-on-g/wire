namespace $ {

	$mol_test({

		'cli builds hello without builder'() {
			$mol_assert_equal( $wire_cli([ 'build', 'wire/demonative/hello' ]), 0 )
			const run = $node.child_process.spawnSync( 'wire/demonative/hello/-/native', [], { encoding: 'utf8' } )
			$mol_assert_equal( { status: run.status, stdout: run.stdout }, { status: 0, stdout: 'Hello, World!\n' } )
		},

		'cli cross compiles with target'() {
			$mol_assert_equal( $wire_cli([ 'build', 'wire/demonative/hello', '--target', 'x86_64-windows-gnu' ]), 0 )
			const head = $node.fs.readFileSync( 'wire/demonative/hello/-/x86_64-windows-gnu/native.exe' ).subarray( 0, 2 ).toString( 'latin1' )
			$mol_assert_equal( head, 'MZ' )
			$mol_assert_equal( $node.fs.existsSync( 'wire/demonative/hello/-/x86_64-windows-gnu/wire/native/main.c' ), true )
		},

		'cli links libraries and subsystem from pragmas of module c'() {
			$mol_assert_equal( $wire_cli([ 'build', 'wire/ffi/gui', '--target', 'x86_64-windows-gnu' ]), 0 )
			const exe = $node.fs.readFileSync( 'wire/ffi/gui/-/x86_64-windows-gnu/native.exe' )
			$mol_assert_equal( exe.readUInt16LE( exe.readUInt32LE( 60 ) + 92 ), 2 )
		},

		'cli prints c'() {
			const run = $node.child_process.spawnSync( 'node', [ 'wire/cli/-/node.js', 'c', 'wire/demonative/hello' ], { encoding: 'utf8' } )
			$mol_assert_equal( run.status, 0 )
			$mol_assert_equal( run.stdout.includes( 'return wire_main( &C_wire_demonative_hello, A_wire_demonative_hello__main, argc, argv );' ), true )
		},

		'cli refuses module without main'() {
			$mol_assert_equal( $wire_cli([ 'build', 'wire/demonative/sheet' ]), 1 )
		},

	})

}

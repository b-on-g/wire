namespace $ {

	const root = 'bog/wire/replay'

	function run( mode: string ) {
		const run = $node.child_process.spawnSync( `${ root }/-/native`, [], { input: `${ mode }\nline\n`, encoding: 'utf8' } )
		return { status: run.status, stdout: run.stdout }
	}

	$mol_test({

		'restart keeps effects when branch changes between attempts'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'lost' ), { status: 0, stdout: 'before\nline\n' } )
		},

		'restart runs effect of branch that was none on first attempt'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'found' ), { status: 0, stdout: 'mid\nafter\nline\n' } )
		},

		'restart skips each repeat of the same place once'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'repeat' ), { status: 0, stdout: 'one\ntwo\nline\n' } )
		},

		'restart counts repeats inside own action call when branch drops a call'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'nested' ), { status: 0, stdout: 'one\ntwo\nline\n' } )
		},

	})

}

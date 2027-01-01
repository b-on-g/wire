namespace $ {

	const root = 'wire/replay'

	function run( mode: string, mark: string ) {
		const script = [
			'dir=$( mktemp -d )',
			'mkfifo "$dir/in"',
			`${ root }/-/native < "$dir/in" > "$dir/out" &`,
			'pid=$!',
			'exec 3> "$dir/in"',
			`printf '%s\\n' ${ mode } >&3`,
			'tries=0',
			`while ! grep -qx '${ mark }' "$dir/out" && [ $tries -lt 100 ]; do sleep 0.05; tries=$(( tries + 1 )); done`,
			`printf 'line\\n' >&3`,
			'exec 3>&-',
			'wait $pid',
			'status=$?',
			'cat "$dir/out"',
			'rm -r "$dir"',
			'exit $status',
		].join( '\n' )
		const run = $node.child_process.spawnSync( 'sh', [ '-c', script ], { encoding: 'utf8' } )
		return { status: run.status, stdout: run.stdout }
	}

	$mol_test({

		'restart keeps effects when branch changes between attempts'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'lost', 'before' ), { status: 0, stdout: 'before\nline\n' } )
		},

		'restart runs effect of branch that was none on first attempt'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'found', 'mid' ), { status: 0, stdout: 'mid\nafter\nline\n' } )
		},

		'restart skips each repeat of the same place once'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'repeat', 'two' ), { status: 0, stdout: 'one\ntwo\nline\n' } )
		},

		'restart counts repeats inside own action call when branch drops a call'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'nested', 'two' ), { status: 0, stdout: 'one\ntwo\nline\n' } )
		},

		'restart returns saved text of foreign action without calling it again'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
			$mol_assert_equal( run( 'stamped', 'go' ), { status: 0, stdout: 'go\nstamp 1 line\n' } )
		},

	})

}

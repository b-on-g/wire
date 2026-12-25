namespace $ {

	const root = 'bog/wire/rt'

	$mol_test({

		'hamt matches model, shares structure and frees every node'() {
			$node.fs.mkdirSync( `${ root }/-/hamt`, { recursive: true } )

			const build = $node.child_process.spawnSync( 'zig', [ 'cc', '-std=c11', '-O1', '-o', '-/hamt/test', 'hamt.test.c', 'hamt.c', 'rt.c' ], { cwd: root, encoding: 'utf8' } )
			$mol_assert_equal( build.stderr, '' )

			const run = $node.child_process.spawnSync( `${ root }/-/hamt/test`, [], { encoding: 'utf8' } )
			$mol_assert_equal( { code: run.status, out: run.stdout, err: run.stderr }, { code: 0, out: 'hamt: ok\n', err: '' } )
		},

	})

}

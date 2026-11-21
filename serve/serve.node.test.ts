namespace $ {

	const root = 'bog/wire/serve'

	function free_port() {
		const run = $node.child_process.spawnSync( 'node', [ '-e', 'const s=require("net").createServer().listen(0,()=>{console.log(s.address().port);s.close()})' ], { encoding: 'utf8' } )
		return Number( run.stdout.trim() )
	}

	function sleep( ms: number ) {
		Atomics.wait( new Int32Array( new SharedArrayBuffer( 4 ) ), 0, 0, ms )
	}

	function call( port: number, method: string, path: string, body = '' ) {
		const args = [ '-s', '-i', '-X', method, `localhost:${ port }${ path }` ]
		if( body ) args.push( '-d', body )
		const run = $node.child_process.spawnSync( 'curl', args, { encoding: 'utf8' } )
		return { code: run.status, text: run.stdout }
	}

	function reply( port: number, method: string, path: string, body = '' ) {
		const { text } = call( port, method, path, body )
		return { status: text.split( ' ' )[1], body: text.split( '\r\n\r\n' )[1] }
	}

	function wait( port: number ) {
		for( let i = 0; i < 100; ++i ) {
			if( call( port, 'GET', '/' ).code === 0 ) return
			sleep( 50 )
		}
		throw new Error( 'server is not listening' )
	}

	$mol_test({

		'native server is built'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
		},

		'orders change free balance over http'() {
			const port = free_port()
			const server = $node.child_process.spawn( `${ root }/-/native`, [], { stdio: [ 'pipe', 'ignore', 'pipe' ] } )
			server.stdin.write( `${ port }\n` )

			try {
				wait( port )
				$mol_assert_equal( reply( port, 'GET', '/free' ), { status: '200', body: '10\n' } )
				$mol_assert_equal( reply( port, 'POST', '/order/o1', '3' ), { status: '200', body: 'ok\n' } )
				$mol_assert_equal( reply( port, 'POST', '/order/o2', '2' ), { status: '200', body: 'ok\n' } )
				$mol_assert_equal( reply( port, 'GET', '/free' ), { status: '200', body: '5\n' } )
				$mol_assert_equal( reply( port, 'POST', '/order/o1', '0' ), { status: '200', body: 'ok\n' } )
				$mol_assert_equal( reply( port, 'GET', '/free' ), { status: '200', body: '8\n' } )
				$mol_assert_equal( reply( port, 'POST', '/order/o1', 'many' ), { status: '404', body: 'not found\n' } )
				$mol_assert_equal( reply( port, 'GET', '/missing' ), { status: '404', body: 'not found\n' } )
				$mol_assert_equal( reply( port, 'GET', '/free' ), { status: '200', body: '8\n' } )
			} finally {
				server.kill()
			}
		},

	})

}

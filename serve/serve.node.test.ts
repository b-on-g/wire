namespace $ {

	const root = 'wire/serve'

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

	const crowd = `
		const http = require( 'http' )
		const [ port, total ] = process.argv.slice( 1 ).map( Number )
		const agent = new http.Agent({ keepAlive: true, maxSockets: 32 })
		const sockets = new Set
		const call = ( method, path, body ) => new Promise( ( done, fail ) => {
			const req = http.request({ port, method, path, agent, headers: { 'content-length': Buffer.byteLength( body ) } }, res => {
				let text = ''
				res.on( 'data', chunk => text += chunk )
				res.on( 'end', () => done({ status: res.statusCode, text }) )
			})
			req.on( 'socket', socket => sockets.add( socket ) )
			req.on( 'error', fail )
			req.end( body )
		})
		const jobs = []
		for( let i = 0; i < total; ++i ) {
			jobs.push( call( 'POST', '/order/c' + i, String( 1 + i % 3 ) ) )
			jobs.push( call( 'GET', '/free', '' ) )
		}
		Promise.all( jobs ).then( async all => {
			const last = await call( 'GET', '/free', '' )
			console.log( JSON.stringify({ all, last, sockets: sockets.size }) )
			agent.destroy()
		}, error => {
			console.error( error )
			process.exit( 1 )
		})
	`

	function crowd_run( port: number, total: number ) {
		const run = $node.child_process.spawnSync( 'node', [ '-e', crowd, String( port ), String( total ) ], { encoding: 'utf8' } )
		if( run.status !== 0 ) throw new Error( run.stderr )
		return JSON.parse( run.stdout ) as {
			all: { status: number, text: string }[]
			last: { status: number, text: string }
			sockets: number
		}
	}

	$mol_test({

		'native server is built'() {
			$mol_assert_equal( $wire_cli([ 'build', root ]), 0 )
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

		'parallel keep-alive clients lose and duplicate nothing'() {
			const port = free_port()
			const server = $node.child_process.spawn( `${ root }/-/native`, [], { stdio: [ 'pipe', 'ignore', 'pipe' ] } )
			server.stdin.write( `${ port }\n` )

			try {
				wait( port )

				const total = 600
				let sum = 0
				for( let i = 0; i < total; ++i ) sum += 1 + i % 3

				const { all, last, sockets } = crowd_run( port, total )
				const orders = all.filter( ( _, index ) => index % 2 === 0 )
				const reads = all.filter( ( _, index ) => index % 2 === 1 ).map( reply => Number( reply.text ) )

				$mol_assert_equal( orders.length, total )
				$mol_assert_equal( orders.every( reply => reply.status === 200 && reply.text === 'ok\n' ), true )
				$mol_assert_equal( reads.every( free => free <= 10 && free >= 10 - sum ), true )
				$mol_assert_equal( sockets <= 33, true )
				$mol_assert_equal( last, { status: 200, text: `${ 10 - sum }\n` } )
			} finally {
				server.kill()
			}
		},

	})

}

namespace $ {

	type Mode = 'test' | 'native'

	function folder( root: string, path: string ) {
		const full = $node.path.join( root, path )
		return $node.fs.existsSync( full ) && $node.fs.statSync( full ).isDirectory()
	}

	function resolve( root: string, name: string ) {
		let path = name.replace( /_/g, '/' )
		while( path && !folder( root, path ) ) path = path.replace( /\/?[^/]*$/, '' )
		return path
	}

	export function $bog_wire_cli_files( root: string, pack: string, mode: 'test' | 'native' ) {
		const uris = [] as string[]
		const seen = new Set< string >()
		const queue = [ pack ]

		while( queue.length ) {
			const dir = queue.shift()!
			if( seen.has( dir ) || !folder( root, dir ) ) continue
			seen.add( dir )

			for( const name of $node.fs.readdirSync( $node.path.join( root, dir ) ).sort() ) {
				if( !/^[a-z0-9].*\.wire$/i.test( name ) ) continue
				if( /\.web\./.test( name ) ) continue
				if( mode === 'native' && /\.test\./.test( name ) ) continue

				const uri = `${ dir }/${ name }`
				const text = $node.fs.readFileSync( $node.path.join( root, uri ), 'utf8' )
				uris.push( uri )

				for( const [ , fqn ] of text.replace( /"(\\.|[^"\\\n])*"/g, '""' ).matchAll( /\$([a-z][a-z0-9_]*)/gi ) ) {
					const found = resolve( root, fqn )
					if( found ) queue.push( found )
				}
			}
		}

		return uris
	}

	const emitter = 'bog/wire/self/emit'

	function native( root: string, binary: string, mode: Mode, pack: string, uris: string[] ) {
		const input = [ mode, pack, ... uris ].join( '\n' ) + '\n'
		const run = $node.child_process.spawnSync( $node.path.join( root, binary ), [], { cwd: root, input, encoding: 'utf8', maxBuffer: 1 << 30 } )
		return run.status === 0 ? run.stdout.replace( /\n$/, '' ) : run.stdout + run.stderr
	}

	function bootstrap( root: string ): number {
		const status = $bog_wire_cli([ 'build', emitter ], root )
		if( status !== 0 ) return status

		const uris = $bog_wire_cli_files( root, emitter, 'native' )
		const stage1 = native( root, `${ emitter }/-/native`, 'native', emitter, uris )

		const out = $node.path.join( root, emitter, '-', 'wire', 'self' )
		$node.fs.mkdirSync( out, { recursive: true } )
		$node.fs.writeFileSync( $node.path.join( out, 'main.c' ), stage1 )
		for( const file of [ 'rt.c', 'rt.h', 'hamt.c', 'hamt.h' ] ) $node.fs.copyFileSync( $node.path.join( root, 'bog/wire/rt', file ), $node.path.join( out, file ) )
		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', '-std=c11', '-O2', '-o', 'self', 'main.c', 'rt.c', 'hamt.c' ], { cwd: out, stdio: 'inherit' } )
		if( cc.status !== 0 ) return cc.status ?? 1

		const stage2 = native( root, $node.path.relative( root, $node.path.join( out, 'self' ) ), 'native', emitter, uris )
		if( stage1 !== stage2 ) {
			console.error( 'wire: compiler built by itself emits other C' )
			return 1
		}

		console.log( $node.path.relative( root, $node.path.join( out, 'self' ) ) )
		return 0
	}

	export function $bog_wire_cli( args: string[], root = $node.process.cwd() ): number {
		if( args[0] === 'bootstrap' ) return bootstrap( root )

		const own = args[0] === 'self'
		if( own ) args = args.slice( 1 )

		const flag = args.indexOf( '--target' )
		const triple = flag >= 0 ? args[ flag + 1 ] : undefined
		if( flag >= 0 ) args = args.filter( ( _, index ) => index !== flag && index !== flag + 1 )
		const [ command, target ] = args

		if( !target || ![ 'build', 'test', 'c' ].includes( command ) ) {
			console.error( 'usage: wire [self] build|test|c <module> [--target <zig-target>] | wire bootstrap' )
			return 2
		}

		const pack = target.replace( /\/+$/, '' )
		const mode: Mode = command === 'test' ? 'test' : 'native'
		const uris = $bog_wire_cli_files( root, pack, mode )
		let code = ''

		if( own ) {
			if( !$node.fs.existsSync( $node.path.join( root, emitter, '-', 'native' ) ) && $bog_wire_cli([ 'build', emitter ], root ) !== 0 ) return 1
			code = native( root, `${ emitter }/-/native`, mode, pack, uris )
			if( !code.startsWith( '#include "rt.h"' ) ) {
				console.error( code )
				return 1
			}
		} else {
			const check = new $bog_wire_check( uris.map( uri => $bog_wire_parse( $node.fs.readFileSync( $node.path.join( root, uri ), 'utf8' ), uri ) ) )
			if( check.errors.length ) {
				for( const error of check.errors ) console.error( error.message )
				return 1
			}
			code = new $bog_wire_emit( check ).program( mode, pack )
		}

		if( command === 'c' ) {
			$node.process.stdout.write( code )
			return 0
		}

		if( !/\nint main\(/.test( code ) ) {
			console.error( mode === 'test' ? `no tests in ${ pack }` : `no action main in ${ pack }/*.native.wire` )
			return 1
		}

		const out = $node.path.join( root, pack, '-', 'wire', mode )
		$node.fs.mkdirSync( out, { recursive: true } )
		$node.fs.writeFileSync( $node.path.join( out, 'main.c' ), code )
		for( const file of [ 'rt.c', 'rt.h', 'hamt.c', 'hamt.h' ] ) $node.fs.copyFileSync( $node.path.join( root, 'bog/wire/rt', file ), $node.path.join( out, file ) )

		const binary = mode === 'test' ? $node.path.join( out, 'test' ) : $node.path.join( root, pack, '-', 'native' )
		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', ...( triple ? [ '-target', triple ] : [] ), '-std=c11', '-O2', '-o', binary, 'main.c', 'rt.c', 'hamt.c' ], { cwd: out, stdio: 'inherit' } )
		if( cc.status !== 0 ) return cc.status ?? 1

		if( mode === 'test' && !triple ) return $node.child_process.spawnSync( binary, [], { stdio: [ 'ignore', 'inherit', 'inherit' ] } ).status ?? 1

		console.log( $node.path.relative( root, binary ) )
		return 0
	}

	if( /bog[\\/]wire[\\/]cli[\\/]-[\\/]node\.js$/.test( $node.process.argv[1] ?? '' ) ) {
		$node.process.exitCode = $bog_wire_cli( $node.process.argv.slice( 2 ) )
	}

}

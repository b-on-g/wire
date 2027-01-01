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

	export function $wire_cli_files( root: string, pack: string, mode: 'test' | 'native' ) {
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

	export function $wire_cli_natives( root: string, uris: string[], mode: Mode ) {
		const dirs = [ ... new Set( uris.map( uri => uri.replace( /\/[^/]*$/, '' ) ) ) ]
		return dirs.flatMap( dir => $node.fs.readdirSync( $node.path.join( root, dir ) ).sort()
			.filter( name => /^[a-z0-9].*\.c$/i.test( name ) && !/\.web\./.test( name ) && ( mode === 'test' || !/\.test\./.test( name ) ) )
			.map( name => `${ dir }/${ name }` ) )
	}

	export function $wire_cli_platform( triple = '' ) {
		return /freestanding/.test( triple ) ? 'freestanding' : 'posix'
	}

	export function $wire_cli_headers( root: string, triple = '', cpu = '' ) {
		const rt = $node.path.join( root, 'wire/rt' )
		const platform = $node.path.join( rt, $wire_cli_platform( triple ) )
		return [
			... triple ? [ '-target', triple ] : [],
			... cpu ? [ `-mcpu=${ cpu }` ] : [],
			... $wire_cli_platform( triple ) === 'freestanding' ? [ '-ffreestanding' ] : [],
			'-std=c11', `-I${ rt }`, `-I${ platform }`,
		]
	}

	export function $wire_cli_links( root: string, uris: string[], out: string, headers: string[] ) {
		const links = uris.filter( uri => $node.fs.readFileSync( $node.path.join( root, uri ), 'utf8' ).includes( '#pragma comment' ) ).flatMap( uri => {
			const expanded = $node.path.join( out, uri.replace( /[\\/]/g, '_' ) + '.i' )
			const cc = $node.child_process.spawnSync( 'zig', [ 'cc', ... headers, '-E', '-o', expanded, $node.path.join( root, uri ) ], { encoding: 'utf8' } )
			if( cc.status !== 0 ) $mol_fail( new Error( cc.stderr ) )
			return $wire_link( $node.fs.readFileSync( expanded, 'utf8' ) )
		} )
		return [ ... new Set( links ) ]
	}

	export function $wire_cli_cc( root: string, triple = '', cpu = '' ) {
		const rt = $node.path.join( root, 'wire/rt' )
		const platform = $node.path.join( rt, $wire_cli_platform( triple ) )
		const sources = [ rt, platform ].flatMap( dir => $node.fs.readdirSync( dir ).sort().filter( name => /^[a-z0-9][^.]*\.c$/i.test( name ) ).map( name => $node.path.join( dir, name ) ) )
		const bare = $wire_cli_platform( triple ) === 'freestanding'
		const wasm = /^wasm/.test( triple )
		return [
			... triple ? [ '-target', triple ] : [],
			... cpu ? [ `-mcpu=${ cpu }` ] : [],
			... bare ? [ '-ffreestanding' ] : [],
			... wasm ? [ '-mllvm', '-wasm-enable-sjlj', '-mexception-handling' ] : [],
			... wasm && bare ? [ '-Wl,--no-entry' ] : [],
			'-std=c11', '-O2', `-I${ rt }`, `-I${ platform }`,
			... sources,
		]
	}

	const emitter = 'wire/self/emit'

	function native( root: string, binary: string, mode: Mode, pack: string, uris: string[] ) {
		const input = [ mode, pack, ... uris ].join( '\n' ) + '\n'
		const run = $node.child_process.spawnSync( $node.path.join( root, binary ), [], { cwd: root, input, encoding: 'utf8', maxBuffer: 1 << 30 } )
		return run.status === 0 ? run.stdout.replace( /\n$/, '' ) : run.stdout + run.stderr
	}

	function bootstrap( root: string ): number {
		const status = $wire_cli([ 'build', emitter ], root )
		if( status !== 0 ) return status

		const uris = $wire_cli_files( root, emitter, 'native' )
		const stage1 = native( root, `${ emitter }/-/native`, 'native', emitter, uris )

		const out = $node.path.join( root, emitter, '-', 'wire', 'self' )
		$node.fs.mkdirSync( out, { recursive: true } )
		$node.fs.writeFileSync( $node.path.join( out, 'main.c' ), stage1 )
		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', ... $wire_cli_cc( root ), '-o', 'self', 'main.c' ], { cwd: out, stdio: 'inherit' } )
		if( cc.status !== 0 ) return cc.status ?? 1

		const stage2 = native( root, $node.path.relative( root, $node.path.join( out, 'self' ) ), 'native', emitter, uris )
		if( stage1 !== stage2 ) {
			console.error( 'wire: compiler built by itself emits other C' )
			return 1
		}

		console.log( $node.path.relative( root, $node.path.join( out, 'self' ) ) )
		return 0
	}

	export function $wire_cli( args: string[], root = $node.process.cwd() ): number {
		if( args[0] === 'bootstrap' ) return bootstrap( root )

		const own = args[0] === 'self'
		if( own ) args = args.slice( 1 )

		const option = ( name: string )=> {
			const flag = args.indexOf( name )
			const value = flag >= 0 ? args[ flag + 1 ] : undefined
			if( flag >= 0 ) args = args.filter( ( _, index ) => index !== flag && index !== flag + 1 )
			return value
		}
		const triple = option( '--target' )
		const cpu = option( '--cpu' )
		const [ command, target ] = args

		if( !target || ![ 'build', 'test', 'c' ].includes( command ) ) {
			console.error( 'usage: wire [self] build|test|c <module> [--target <zig-target>] [--cpu <zig-cpu>] | wire bootstrap' )
			return 2
		}

		const pack = target.replace( /\/+$/, '' )
		const mode: Mode = command === 'test' ? 'test' : 'native'
		const uris = $wire_cli_files( root, pack, mode )
		let code = ''

		if( own ) {
			if( !$node.fs.existsSync( $node.path.join( root, emitter, '-', 'native' ) ) && $wire_cli([ 'build', emitter ], root ) !== 0 ) return 1
			code = native( root, `${ emitter }/-/native`, mode, pack, uris )
			if( !code.startsWith( '#include <rt.h>' ) ) {
				console.error( code )
				return 1
			}
		} else {
			const check = new $wire_check( uris.map( uri => $wire_parse( $node.fs.readFileSync( $node.path.join( root, uri ), 'utf8' ), uri ) ) )
			if( check.errors.length ) {
				for( const error of check.errors ) console.error( error.message )
				return 1
			}
			code = new $wire_emit( check ).program( mode, pack )
		}

		if( command === 'c' ) {
			$node.process.stdout.write( code )
			return 0
		}

		if( !/\nint main\(/.test( code ) ) {
			console.error( mode === 'test' ? `no tests in ${ pack }` : `no action main in ${ pack }/*.native.wire` )
			return 1
		}

		const folder = $node.path.join( root, pack, '-', ... triple ? [ triple ] : [], ... triple && cpu ? [ cpu ] : [] )
		const out = $node.path.join( folder, 'wire', mode )
		const exe = triple?.includes( 'windows' ) ? '.exe' : ''
		$node.fs.mkdirSync( out, { recursive: true } )
		$node.fs.writeFileSync( $node.path.join( out, 'main.c' ), code )

		const binary = mode === 'test' ? $node.path.join( out, 'test' + exe ) : $node.path.join( folder, 'native' + exe )
		const natives = $wire_cli_natives( root, uris, mode )
		const links = $wire_cli_links( root, natives, out, $wire_cli_headers( root, triple, cpu ) )
		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', ... $wire_cli_cc( root, triple, cpu ), '-o', binary, 'main.c', ... natives.map( uri => $node.path.join( root, uri ) ), ... links ], { cwd: out, stdio: 'inherit' } )
		if( cc.status !== 0 ) return cc.status ?? 1

		if( mode === 'test' && !triple ) return $node.child_process.spawnSync( binary, [], { stdio: [ 'ignore', 'inherit', 'inherit' ] } ).status ?? 1

		console.log( $node.path.relative( root, binary ) )
		return 0
	}

	if( /(^|[\\/])wire[\\/]cli[\\/]-[\\/]node\.js$/.test( $node.process.argv[1] ?? '' ) ) {
		$node.process.exitCode = $wire_cli( $node.process.argv.slice( 2 ) )
	}

}

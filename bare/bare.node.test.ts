namespace $ {

	function build( triple: string, cpu = '', module = 'wire/bare' ) {
		const uris = $wire_cli_files( '.', module, 'native' )
		const check = new $wire_check( uris.map( uri => $wire_parse( $node.fs.readFileSync( uri, 'utf8' ), uri ) ) )
		const dir = $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'wire_bare_' ) )
		$node.fs.writeFileSync( $node.path.join( dir, 'main.c' ), new $wire_emit( check ).program( 'native', module ) )
		const natives = $wire_cli_natives( '.', uris, 'native' ).map( uri => $node.path.resolve( uri ) )
		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', ... $wire_cli_cc( $node.path.resolve( '.' ), triple, cpu ), '-o', 'out', 'main.c', ... natives ], { cwd: dir, encoding: 'utf8' } )
		$mol_assert_equal( cc.stderr, '' )
		return dir
	}

	function posix() {
		const dir = build( '' )
		const run = $node.child_process.spawnSync( './out', [], { cwd: dir, encoding: 'utf8' } )
		$node.fs.rmSync( dir, { recursive: true, force: true } )
		return { code: run.status, stdout: run.stdout, stderr: run.stderr }
	}

	function wasm() {
		const dir = build( 'wasm32-freestanding' )
		const module = new WebAssembly.Module( $node.fs.readFileSync( $node.path.join( dir, 'out' ) ) )
		$node.fs.rmSync( dir, { recursive: true, force: true } )

		const chunks = [ [], [], [] ] as Uint8Array[][]
		let memory = null as null | WebAssembly.Memory
		const write = ( stream: number, at: number, len: number )=> {
			chunks[ stream ].push( new Uint8Array( memory!.buffer, at, len ).slice() )
		}

		const instance = new WebAssembly.Instance( module, { env: { write } } )
		const exports = instance.exports as any
		memory = exports.memory
		const code = exports.wire_start()
		const text = ( stream: number )=> new TextDecoder().decode( Buffer.concat( chunks[ stream ] ) )

		return { code, stdout: text( 1 ), stderr: text( 2 ), peak: Number( exports.wire_arena_peak() ) }
	}

	function echo_posix( input: string ) {
		const dir = build( '', '', 'wire/bare/echo' )
		const run = $node.child_process.spawnSync( './out', [], { cwd: dir, encoding: 'utf8', input } )
		$node.fs.rmSync( dir, { recursive: true, force: true } )
		return { code: run.status, stdout: run.stdout, stderr: run.stderr }
	}

	function echo_live( lines: number, marks: number[] ) {
		const dir = build( 'wasm32-freestanding', '', 'wire/bare/echo' )
		const module = new WebAssembly.Module( $node.fs.readFileSync( $node.path.join( dir, 'out' ) ) )
		$node.fs.rmSync( dir, { recursive: true, force: true } )

		let memory = null as null | WebAssembly.Memory
		const instance = new WebAssembly.Instance( module, { env: { write: ()=> {} } } )
		const exports = instance.exports as any
		memory = exports.memory

		const live = [] as number[]
		exports.wire_start()
		for( let line = 1; line <= lines; ++line ) {
			new Uint8Array( memory!.buffer, exports.wire_input_bytes( 1 ), 1 ).set( [ 0x31 ] )
			exports.wire_input( 1 )
			if( marks.includes( line ) ) live.push( Number( exports.wire_arena_live() ) )
		}
		live.push( exports.wire_input_end() )

		return live
	}

	function echo_wasm( chunks: string[] ) {
		const dir = build( 'wasm32-freestanding', '', 'wire/bare/echo' )
		const module = new WebAssembly.Module( $node.fs.readFileSync( $node.path.join( dir, 'out' ) ) )
		$node.fs.rmSync( dir, { recursive: true, force: true } )

		const out = [ '', '', '' ]
		let memory = null as null | WebAssembly.Memory
		const write = ( stream: number, at: number, len: number )=> {
			out[ stream ] += new TextDecoder().decode( new Uint8Array( memory!.buffer, at, len ) )
		}

		const instance = new WebAssembly.Instance( module, { env: { write } } )
		const exports = instance.exports as any
		memory = exports.memory

		const codes = [ exports.wire_start() ]
		for( const chunk of chunks ) {
			const bytes = new TextEncoder().encode( chunk )
			new Uint8Array( memory!.buffer, exports.wire_input_bytes( bytes.length ), bytes.length ).set( bytes )
			codes.push( exports.wire_input( bytes.length ) )
		}
		codes.push( exports.wire_input_end() )

		return { codes, stdout: out[ 1 ], stderr: out[ 2 ] }
	}

	$mol_test({

		'wasm32-freestanding takes stdin from the host and returns to it while waiting'() {
			const host = echo_posix( '1\n2\n39' )
			const bare = echo_wasm( [ '1', '2\n39' ] )
			$mol_assert_equal( bare.stdout, host.stdout )
			$mol_assert_equal( bare.stderr, host.stderr )
			$mol_assert_equal( host.stdout, 'жду\n1 1\n2 3\n39 42\nитог 42\n' )
			$mol_assert_equal( bare.codes, [ -1, -1, -1, host.code ] )
		},

		'read input lines are freed when nobody observes them'() {
			const [ first, last, code ] = echo_live( 5000, [ 1000, 5000 ] )
			$mol_assert_equal( last, first )
			$mol_assert_equal( code, 0 )
		},

		'wasm32-freestanding prints through the host hook exactly what posix prints'() {
			const host = posix()
			const { peak, ... bare } = wasm()
			$mol_assert_equal( bare, host )
			$mol_assert_equal( host.stdout.split( '\n' ).slice( 0, 3 ), [ 'wire без ОС', 'квадраты 1 4 9 16 25, сумма 55', 'дроби 6 0.3 0.666667 3e+06' ] )
			$mol_assert_equal( peak > 0 && peak < 16384, true )
		},

		'cortex-m3 freestanding links'() {
			const dir = build( 'thumb-freestanding-eabi', 'cortex_m3' )
			const elf = $node.fs.readFileSync( $node.path.join( dir, 'out' ) )
			$node.fs.rmSync( dir, { recursive: true, force: true } )
			$mol_assert_equal( [ elf.readUInt32BE( 0 ), elf[ 4 ], elf.readUInt16LE( 18 ) ], [ 0x7f454c46, 1, 40 ] )
		},

	})

}

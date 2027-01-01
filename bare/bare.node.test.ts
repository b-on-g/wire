namespace $ {

	function build( triple: string, cpu = '' ) {
		const uris = $wire_cli_files( '.', 'wire/bare', 'native' )
		const check = new $wire_check( uris.map( uri => $wire_parse( $node.fs.readFileSync( uri, 'utf8' ), uri ) ) )
		const dir = $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'wire_bare_' ) )
		$node.fs.writeFileSync( $node.path.join( dir, 'main.c' ), new $wire_emit( check ).program( 'native', 'wire/bare' ) )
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

	$mol_test({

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

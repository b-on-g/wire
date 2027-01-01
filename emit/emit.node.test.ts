namespace $ {

	function build( sources: { uri: string, text: string }[], mode: 'test' | 'native' = 'test', input = '' ) {
		const modules = sources.map( source => $wire_parse( source.text, source.uri ) )
		const check = new $wire_check( modules )
		if( check.errors.length ) $mol_fail( new Error( check.errors.map( error => error.message ).join( '\n' ) ) )

		const dir = $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'wire_' ) )
		$node.fs.writeFileSync( $node.path.join( dir, 'test.c' ), new $wire_emit( check ).program( mode ) )

		const cc = $node.child_process.spawnSync( 'zig', [ 'cc', '-std=c11', '-O1', '-Werror', '-Wno-unused-variable', '-o', 'test', 'test.c', ... [ `-I${ $node.path.resolve( 'wire/rt' ) }`, ... [ 'rt.c', 'hamt.c', 'posix/posix.c' ].map( file => $node.path.resolve( 'wire/rt', file ) ) ] ], { cwd: dir, encoding: 'utf8' } )
		if( cc.status ) $mol_fail( new Error( cc.stderr ) )

		const run = $node.child_process.spawnSync( './test', [], { cwd: dir, encoding: 'utf8', input } )
		$node.fs.rmSync( dir, { recursive: true, force: true } )
		return { status: run.status, stdout: run.stdout, stderr: run.stderr }
	}

	function shop( entry = 'shop.test.wire' ) {
		const paths = [ 'catalog/catalog.wire', 'cart/cart.wire', 'line/line.wire', 'shop.wire', entry ]
		return paths.map( path => {
			const uri = `wire/shop/${ path }`
			return { uri, text: $node.fs.readFileSync( uri, 'utf8' ) }
		} )
	}

	$mol_test({

		'shop tests pass without leaks'() {
			$mol_assert_equal( build( shop() ), {
				status: 0,
				stdout: [
					'ok $wire_shop_test.total_follows_cart',
					'ok $wire_shop_test.removed_line_leaves_receipt',
					'',
				].join( '\n' ),
				stderr: '',
			} )
		},

		'native main runs tasks with tick between'() {
			$mol_assert_equal( build( shop( 'shop.native.wire' ), 'native' ), {
				status: 0,
				stdout: [
					'tea x1 = 120', 'cake x1 = 300', 'total 420', '--',
					'tea x2 = 240', 'cake x1 = 280', 'total 520', '--',
					'cake x1 = 280', 'total 280', '--',
					'',
				].join( '\n' ),
				stderr: '',
			} )
		},

		'after on other object and print'() {
			const result = build([{
				uri: 'wire/emit/case.native.wire',
				text: [
					'object $wire_emit_case_log {',
					'	solid lines( next?: list text ) { return next ?? [] }',
					'	action flush() {',
					'		print( lines.join( "," ) )',
					'	}',
					'}',
					'object $wire_emit_case {',
					'	solid log() { return $wire_emit_case_log() }',
					'	action main() {',
					'		log.lines( [ "a", "b" ] )',
					'		after( log.flush )',
					'		print( "first" )',
					'	}',
					'}',
				].join( '\n' ),
			}], 'native' )
			$mol_assert_equal( result, { status: 0, stdout: 'first\na,b\n', stderr: '' } )
		},

		'repl waits for each line'() {
			const result = build([{
				uri: 'wire/emit/case.native.wire',
				text: [
					'object $wire_emit_case {',
					'	solid seen( next?: int ) { return next ?? 0 }',
					'	line() { return stdin( seen ) }',
					'	said() { return line ?? "" }',
					'	shout() { return "> {said}" }',
					'	action main() {',
					'		step()',
					'	}',
					'	action step() {',
					'		if line == none {',
					'			print( "bye" )',
					'		} else {',
					'			echo()',
					'		}',
					'	}',
					'	action echo() {',
					'		print( shout )',
					'		seen( seen + 1 )',
					'		after( step )',
					'	}',
					'}',
				].join( '\n' ),
			}], 'native', 'a\nb\n' )
			$mol_assert_equal( result, { status: 0, stdout: '> a\n> b\nbye\n', stderr: '' } )
		},

		'action retry skips done effects'() {
			const result = build([{
				uri: 'wire/emit/case.native.wire',
				text: [
					'object $wire_emit_case {',
					'	solid count( next?: int ) { return next ?? 0 }',
					'	prefix() { return "<" }',
					'	first() { return prefix + ( stdin( 0 ) ?? "-" ) }',
					'	second() { return stdin( 1 ) ?? "-" }',
					'	action main() {',
					'		print( "start" )',
					'		count( count + 1 )',
					'		print( "got {first}" )',
					'		count( count + 1 )',
					'		print( "then {second}" )',
					'		print( "count {count}" )',
					'	}',
					'}',
				].join( '\n' ),
			}], 'native', 'x\ny' )
			$mol_assert_equal( result, { status: 0, stdout: 'start\ngot <x\nthen y\ncount 2\n', stderr: '' } )
		},

		'stdin is empty in tests'() {
			const result = build([{
				uri: 'wire/emit/case.test.wire',
				text: [
					'object $wire_emit_case {',
					'	action empty() {',
					'		assert( stdin( 0 ) == none )',
					'	}',
					'}',
				].join( '\n' ),
			}], 'test', 'ignored\n' )
			$mol_assert_equal( result, { status: 0, stdout: 'ok $wire_emit_case.empty\n', stderr: '' } )
		},

		'logic short circuits recursion'() {
			const result = build([{
				uri: 'wire/emit/case.test.wire',
				text: [
					'object $wire_emit_case {',
					'	down( n: int ): bool { return n > 0 && down( n - 1 ) }',
					'	up( n: int ): bool { return n <= 0 || up( n - 1 ) }',
					'	action stops() {',
					'		assert( !down( 5 ) )',
					'		assert( up( 5 ) )',
					'	}',
					'}',
				].join( '\n' ),
			}] )
			$mol_assert_equal( result, { status: 0, stdout: 'ok $wire_emit_case.stops\n', stderr: '' } )
		},

		'text operations'() {
			const result = build([{
				uri: 'wire/emit/case.test.wire',
				text: [
					'object $wire_emit_case {',
					'	line() { return "  A1 = 2 + 3  " }',
					'	clean() { return line.trim }',
					'	eq() { return clean.find( "=" ) ?? -1 }',
					'	name() { return clean.slice( 0, eq ).trim }',
					'	source() { return clean.slice( eq + 1, clean.size ).trim }',
					'	parts() { return source.split( " + " ) }',
					'	action ops() {',
					'		assert( clean == "A1 = 2 + 3" )',
					'		assert( eq == 3 )',
					'		assert( name == "A1" )',
					'		assert( parts == [ "2", "3" ] )',
					'		assert( "42".int == 42 )',
					'		assert( "4x".int == none )',
					'		assert( "2.5".float == 2.5 )',
					'		assert( "жук".size == 3 )',
					'		assert( "жук".chars == [ "ж", "у", "к" ] )',
					'		assert( "жук".slice( 1, 3 ) == "ук" )',
					'		assert( "x".find( "y" ) == none )',
					'		assert( "a{ name + "!" }c" == "aA1!c" )',
					'	}',
					'}',
				].join( '\n' ),
			}] )
			$mol_assert_equal( result, { status: 0, stdout: 'ok $wire_emit_case.ops\n', stderr: '' } )
		},

		'failed assert fails the test'() {
			const result = build([{
				uri: 'wire/emit/case.test.wire',
				text: [
					'object $wire_emit_case {',
					'	solid count( next?: int ) { return next ?? 1 }',
					'	twice() { return count * 2 }',
					'	action wrong() {',
					'		count( 5 )',
					'		assert( twice == 11 )',
					'	}',
					'	action right() {',
					'		count( 5 )',
					'		assert( twice == 10 )',
					'	}',
					'}',
				].join( '\n' ),
			}])
			$mol_assert_equal( result, {
				status: 1,
				stdout: 'fail $wire_emit_case.wrong\nok $wire_emit_case.right\n',
				stderr: 'assert failed at wire/emit/case.test.wire:6:9\n',
			} )
		},

		'uncaught fail stops the test with place and reason'() {
			const result = build([{
				uri: 'wire/emit/case.test.wire',
				text: [
					'object $wire_emit_case {',
					'	solid count( next?: int ) { return next ?? 1 }',
					'	checked() { return count > 3 ? fail( "too many {count}" ) : count }',
					'	action wrong() {',
					'		count( 5 )',
					'		assert( checked == 5 )',
					'		print( "unreached" )',
					'	}',
					'	action right() {',
					'		assert( checked == 1 )',
					'	}',
					'}',
				].join( '\n' ),
			}])
			$mol_assert_equal( result, {
				status: 1,
				stdout: 'fail $wire_emit_case.wrong\nok $wire_emit_case.right\n',
				stderr: 'failed at wire/emit/case.test.wire:3:33: too many 5\n',
			} )
		},

		'uncaught fail in main exits with code 1'() {
			const result = build([{
				uri: 'wire/emit/case.native.wire',
				text: [
					'object $wire_emit_case {',
					'	action main() {',
					'		print( "start" )',
					'		fail( "broken" )',
					'		print( "unreached" )',
					'	}',
					'}',
				].join( '\n' ),
			}], 'native' )
			$mol_assert_equal( result, { status: 1, stdout: 'start\n', stderr: 'failed at wire/emit/case.native.wire:4:3: broken\n' } )
		},

		'values and objects are freed'() {
			const result = build([{
				uri: 'wire/emit/case.test.wire',
				text: [
					'type $wire_emit_case_pair {',
					'	name: text',
					'	size: int',
					'}',
					'object $wire_emit_case_item {',
					'	name: text',
					'	label() { return "<{name}>" }',
					'}',
					'object $wire_emit_case {',
					'	solid pairs( next?: list $wire_emit_case_pair ) { return next ?? [] }',
					'	name_of( pair: $wire_emit_case_pair ) { return pair.name }',
					'	size_of( pair: $wire_emit_case_pair ) { return pair.size }',
					'	names() { return pairs.sort( size_of ).map( name_of ) }',
					'	item( name: text ) {',
					'		return $wire_emit_case_item {',
					'			name <= name',
					'		}',
					'	}',
					'	label_of( item: $wire_emit_case_item ) { return item.label }',
					'	labels() { return names.map( item ).map( label_of ) }',
					'	found( name: text ) { return pairs.find( name_of, name )?.size ?? -1 }',
					'	action fill() {',
					'		pairs( [ $wire_emit_case_pair{ name: "b", size: 2 }, $wire_emit_case_pair{ name: "a", size: 1 } ] )',
					'		assert( labels == [ "<a>", "<b>" ] )',
					'		pairs( pairs.drop( name_of, "a" ) )',
					'		assert( labels == [ "<b>" ] )',
					'		assert( found( "b" ) == 2 )',
					'		assert( found( "z" ) == -1 )',
					'		pairs( pairs.upsert( name_of, "b", $wire_emit_case_pair{ name: "b", size: 7 } ) )',
					'		assert( found( "b" ) == 7 )',
					'	}',
					'}',
				].join( '\n' ),
			}])
			$mol_assert_equal( result, { status: 0, stdout: 'ok $wire_emit_case.fill\n', stderr: '' } )
		},

		'lldb stops and backtraces on wire lines'() {
			const text = [
				'object $wire_emit_case {',
				'',
				'	checked( n: int ) {',
				'		return n >= 0 ? n : fail( "negative {n}" )',
				'	}',
				'',
				'	action main() {',
				'		print( "{checked( 1 )}" )',
				'		print( "{checked( -1 )}" )',
				'	}',
				'',
				'}',
			].join( '\n' )
			const check = new $wire_check([ $wire_parse( text, 'wire/emit/case.native.wire' ) ])
			const code = new $wire_emit( check ).program( 'native' )

			const dir = $node.fs.mkdtempSync( $node.path.join( $node.os.tmpdir(), 'wire_' ) )
			$node.fs.writeFileSync( $node.path.join( dir, 'main.c' ), code )
			const cc = $node.child_process.spawnSync( 'zig', [ 'cc', '-std=c11', '-O2', `-I${ $node.path.resolve( 'wire/rt' ) }`, '-o', 'native', 'main.c', ... [ 'rt.c', 'hamt.c', 'posix/posix.c' ].map( file => $node.path.resolve( 'wire/rt', file ) ) ], { cwd: dir, encoding: 'utf8' } )
			const lldb = $node.child_process.spawnSync( 'lldb', [ '-b', '-o', 'b case.native.wire:9', '-o', 'b wire_fail', '-o', 'run', '-o', 'bt', '-o', 'continue', '-o', 'bt', '-o', 'continue', 'native' ], { cwd: dir, encoding: 'utf8' } )
			$node.fs.rmSync( dir, { recursive: true, force: true } )

			const frames = ( lldb.stdout ?? '' ).split( '\n' )
				.map( line => /frame #\d+: .*`(\w+)\(.*\) at ([^ :]+\.wire):(\d+)/.exec( line ) )
				.filter( found => found )
				.map( found => `${ found![1] } ${ found![2] }:${ found![3] }` )

			$mol_assert_equal( code.includes( '\t#line 9 "wire/emit/case.native.wire"\n\twire_val t' ), true )
			$mol_assert_equal( cc.stderr, '' )
			$mol_assert_equal( frames, [
				'A_wire_emit_case__main case.native.wire:9',
				'A_wire_emit_case__main case.native.wire:9',
				'F_wire_emit_case__checked case.native.wire:4',
				'A_wire_emit_case__main case.native.wire:9',
			] )
		},

	})

}

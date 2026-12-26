namespace $ {

	const root = 'bog/wire/self/check'

	function folder( path: string ) {
		return $node.fs.existsSync( path ) && $node.fs.statSync( path ).isDirectory()
	}

	function resolve( name: string ) {
		let path = name.replace( /_/g, '/' )
		while( path && !folder( path ) ) path = path.replace( /\/?[^/]*$/, '' )
		return path
	}

	function program( pack: string ) {
		const paths = [] as string[]
		const seen = new Set< string >()
		const queue = [ pack ]

		while( queue.length ) {
			const dir = queue.shift()!
			if( seen.has( dir ) || !folder( dir ) ) continue
			seen.add( dir )

			for( const name of $node.fs.readdirSync( dir ).sort() ) {
				if( !/^[a-z0-9].*\.wire$/i.test( name ) || /\.web\./.test( name ) ) continue
				const path = `${ dir }/${ name }`
				paths.push( path )
				const text = $node.fs.readFileSync( path, 'utf8' )
				for( const [ , fqn ] of text.replace( /"(\\.|[^"\\\n])*"/g, '""' ).matchAll( /\$([a-z][a-z0-9_]*)/gi ) ) {
					const found = resolve( fqn )
					if( found ) queue.push( found )
				}
			}
		}

		return paths
	}

	function packs( dir: string ): string[] {
		const entries = $node.fs.readdirSync( dir, { withFileTypes: true } )
		const own = entries.some( entry => entry.isFile() && entry.name.endsWith( '.wire' ) ) ? [ dir ] : []
		return [ ... own, ... entries.filter( entry => entry.isDirectory() && !/^[-.]/.test( entry.name ) && entry.name !== 'zed' ).flatMap( entry => packs( `${ dir }/${ entry.name }` ) ) ]
	}

	function expected( paths: string[] ) {
		const modules = paths.map( path => $bog_wire_parse( $node.fs.readFileSync( path, 'utf8' ), path ) )
		const check = new $bog_wire_check( modules )
		return check.errors.map( error => `${ error.span.uri }:${ error.span.row }:${ error.span.col } ${ error.reason }` )
	}

	function actual( paths: string[] ) {
		const run = $node.child_process.spawnSync( `${ root }/-/native`, [], { input: paths.join( '\n' ) + '\n', encoding: 'utf8' } )
		$mol_assert_equal( run.status, 0 )
		return run.stdout.replace( /\n$/, '' ).split( '\n' ).filter( Boolean )
	}

	function compare( name: string, files: string[][] ) {
		const paths = files.map( ( lines, index ) => {
			const path = `${ root }/-/${ name }_${ index }.wire`
			$node.fs.writeFileSync( path, lines.join( '\n' ) )
			return path
		} )
		const errors = expected( paths )
		$mol_assert_equal( actual( paths ), errors )
		return errors
	}

	function sample( name: string, ... files: string[][] ) {
		$mol_assert_equal( compare( name, files ).length > 0, true )
	}

	$mol_test({

		'native checker is built'() {
			$mol_assert_equal( $bog_wire_cli([ 'build', root ]), 0 )
		},

		'all packs check clean like ts checker'() {
			const all = packs( 'bog/wire' )
			$mol_assert_equal( all.length > 20, true )
			for( const pack of all ) {
				const paths = program( pack )
				$mol_assert_equal( expected( paths ), [] )
				$mol_assert_equal( actual( paths ), [] )
			}
		},

		'cases of ts checker match'() {
			const names = Object.keys( $bog_wire_check_cases )
			$mol_assert_equal( names.length > 20, true )
			names.forEach( ( name, index ) => compare( `case${ index }`, [ $bog_wire_check_cases[ name ] ] ) )
		},

		'field names are not reads of own members in fold step'() {
			$mol_assert_equal( compare( 'purity', [ [
				'type $bog_wire_check_r { value: int }',
				'object $bog_wire_check_x {',
				'	value() { return 1 }',
				'	step( acc: int, r: $bog_wire_check_r ) { return acc + r.value }',
				'	total( rs: list $bog_wire_check_r ) { return rs.fold( step, 0 ) }',
				'}',
			] ] ), [] )
		},

		'declaration errors match ts checker'() {
			sample( 'records', [
				'type $bog_wire_check_node {',
				'	kids: list $bog_wire_check_node',
				'	next: $bog_wire_check_node?',
				'	named: dict text $bog_wire_check_node',
				'}',
				'type $bog_wire_check_loop { self: $bog_wire_check_loop }',
				'type $bog_wire_check_a { b: $bog_wire_check_b }',
				'type $bog_wire_check_b { a: $bog_wire_check_a, kids: list $bog_wire_check_b }',
			] )
			sample( 'duplicates', [
				'object $bog_wire_check_x {',
				'	a() { return 1 }',
				'	a() { return 2 }',
				'}',
				'object $bog_wire_check_x {}',
			] )
			sample( 'fields', [
				'type $bog_wire_check_r {',
				'	a: int',
				'	a: text',
				'	b: list $bog_wire_check_missing?',
				'	c: dict float $bog_wire_check_gone',
				'	d: dict $bog_wire_check_nope int',
				'}',
			] )
			sample( 'params', [
				'object $bog_wire_check_x {',
				'	p: $bog_wire_check_none',
				'	q: dict bool int',
				'	m( a: int, a: text, b: list $bog_wire_check_none ): $bog_wire_check_z { return 1 }',
				'	action act( n: $bog_wire_check_w, n: int ) {',
				'	}',
				'}',
			] )
			sample( 'files', [
				'type $bog_wire_check_a { x: int }',
			], [
				'object $bog_wire_check_b {}',
				'type $bog_wire_check_a { y: $bog_wire_check_c }',
			] )
		},

		'expression errors match ts checker'() {
			sample( 'operands', [
				'object $bog_wire_check_x {',
				'	a() { return 1 + "x" }',
				'	b() { return 1 ?? 2 }',
				'	c() { return 1.5 * 2 }',
				'	d() { return !1 }',
				'	e() { return true ? 1 : "x" }',
				'	f() { return "{[ 1 ]}" }',
				'	g() { return -"a" }',
				'	h() { return 1 < "a" }',
				'	i() { return [ 1 ] < [ 2 ] }',
				'	j() { return true && 1 }',
				'	k() { return 1 == "a" }',
				'	l() { return none ?? 1 }',
				'	m() { return 2 ? 1 : 2 }',
				'	n() { return "a" + "b" - "c" }',
				'}',
			] )
			sample( 'names', [
				'object $bog_wire_check_x {',
				'	a() { return missing + 1 }',
				'	b() { return $bog_wire_check_y() }',
				'	c: $bog_wire_check_z',
				'	d() { return $bog_wire_check_x }',
				'	e() { return self }',
				'	f( p: int ) { return p + q }',
				'	action g() {',
				'	}',
				'	h() { return g }',
				'	i( n: int ) { return n }',
				'	j() { return i }',
				'	k() { return [ ... 1 ] }',
				'}',
			] )
			sample( 'maybe', [
				'object $bog_wire_check_item {',
				'	sku: text',
				'	label() { return "#{sku}" }',
				'}',
				'object $bog_wire_check_x {',
				'	solid found( next?: $bog_wire_check_item ) { return next }',
				'	bad() { return found.sku }',
				'	good(): text { return found?.sku ?? "" }',
				'	never() { return good?.size }',
				'	label(): text { return found?.label ?? 1 }',
				'	other(): $bog_wire_check_item? { return none }',
				'	method() { return other?.keyed }',
				'	keyed( n: int ) { return n }',
				'}',
			] )
			sample( 'fields', [
				'type $bog_wire_check_r { a: int, b: list text }',
				'object $bog_wire_check_x {',
				'	r: $bog_wire_check_r',
				'	d: dict text int',
				'	a() { return r.a + r.c }',
				'	b() { return r.b.sum }',
				'	c() { return r.b.size + r.b.first }',
				'	e() { return d.size + d.values }',
				'	f(): list int { return d.keys }',
				'	g() { return "x".size + "x".trim.chars.size + ( "1".int ?? 0 ) + "x".upper }',
				'	h() { return 1.width }',
				'	i() { return [ 1.5 ].sum + [].sum }',
				'	j() { return self.zz }',
				'	k(): text { return 1 }',
				'	l(): $bog_wire_check_r { return r }',
				'}',
			] )
			sample( 'literals', [
				'object $bog_wire_check_x {',
				'	a() { return [ 1, "a", 2 ] }',
				'	b() { return [ 1, none, 2 ] }',
				'	c() { return [ ... [ 1 ], ... [ "a" ], ... "x" ] }',
				'	d() { return [ "a": 1, 2: 3 ] }',
				'	e() { return [ 1.5: 1 ] }',
				'	f() { return [ "a": 1, "b": "c" ] }',
				'	g() { return [ missing, 1 ].sum + "x" }',
				'	h() { return [ [ 1 ], [] ] }',
				'	i(): list int? { return [ 1, none ] }',
				'	j() { return "{1}{true}{1.5}{"x"}{none}" }',
				'}',
			] )
			sample( 'cycles', [
				'object $bog_wire_check_x {',
				'	a() { return b + 1 }',
				'	b() { return a }',
				'	d(): int { return e }',
				'	e() { return d }',
				'	f() { return g.size }',
				'	g() { return h }',
				'	h() { return [ f ] }',
				'	i() { return i }',
				'}',
				'object $bog_wire_check_y {',
				'	other: $bog_wire_check_z',
				'	p() { return other.q }',
				'}',
				'object $bog_wire_check_z {',
				'	owner: $bog_wire_check_y',
				'	q() { return owner.p }',
				'}',
			] )
			sample( 'declared', [
				'object $bog_wire_check_x {',
				'	a(): text { return 1 }',
				'	b(): int? { return none }',
				'	c(): list int { return [] }',
				'	d(): dict text int { return [:] }',
				'	e(): float { return 1 }',
				'}',
			] )
		},

	})

}

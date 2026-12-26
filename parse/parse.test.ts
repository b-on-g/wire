namespace $ {

	function expr( source: string ) {
		return $bog_wire_ast_dump( $bog_wire_parse( `object $bog_wire_parse_t {\n\te() { return ${ source } }\n}` ) ).replace( /^\(object \$bog_wire_parse_t\n\t\(memo e (.*)\)\)$/s, '$1' )
	}

	function failure( source: string ) {
		try {
			$bog_wire_parse( source )
		} catch( error: any ) {
			return `${ error.reason } ${ error.span.row }:${ error.span.col }`
		}
		return 'no error'
	}

	$mol_test({

		'binary precedence'() {
			$mol_assert_equal( expr( 'a + b * c - d' ), '(- (+ a (* b c)) d)' )
			$mol_assert_equal( expr( 'a ?? b || c && d' ), '(?? a (|| b (&& c d)))' )
			$mol_assert_equal( expr( 'a == b < c' ), '(== a (< b c))' )
			$mol_assert_equal( expr( '( a + b ) * c' ), '(* (+ a b) c)' )
		},

		'unary binds tighter than binary'() {
			$mol_assert_equal( expr( '!a && -b * c' ), '(&& (! a) (* (- b) c))' )
		},

		'cond nests to the right'() {
			$mol_assert_equal( expr( 'a == b ? c : d ? e : f' ), '(? (== a b) c (? d e f))' )
		},

		'postfix chain'() {
			$mol_assert_equal( expr( 'cart.qty( sku, 1 )?.qty.x' ), '(. (?. (call (. cart qty) sku 1) qty) x)' )
		},

		'literals'() {
			$mol_assert_equal( expr( '[ 1, 2.5, ... xs, true, none ]' ), '[1 2.5 ...xs true none]' )
			$mol_assert_equal( expr( '[]' ), '[]' )
		},

		'dict literals'() {
			$mol_assert_equal( expr( '[ "a": 1, "b": x ? 2 : 3 ]' ), '["a":1 "b":(? x 2 3)]' )
			$mol_assert_equal( expr( '[:]' ), '[:]' )
			$mol_assert_equal( expr( '[ k: 1, ]' ), '[k:1]' )
		},

		'dict type'() {
			const source = 'object $bog_wire_parse_x {\n\tpair( a: dict text int?, b: dict int list text ) { return a }\n}'
			$mol_assert_equal( $bog_wire_ast_dump( $bog_wire_parse( source ) ).includes( 'a: dict text int?, b: dict int list text' ), true )
		},

		'text interpolation'() {
			$mol_assert_equal( expr( '"{sku} x{qty + 1} = \\{sum\\}\\n"' ), '(text sku " x" (+ qty 1) " = {sum}\\n")' )
			$mol_assert_equal( expr( '"plain"' ), '"plain"' )
		},

		'object with binds'() {
			$mol_assert_equal( expr( '$bog_wire_parse_line {\n\t\tsku <= key\n\t\tcart <= cart.main\n\t}' ), '($bog_wire_parse_line sku<=key cart<=(. cart main))' )
			$mol_assert_equal( expr( '$bog_wire_parse_cart()' ), '($bog_wire_parse_cart)' )
		},

		'record with short and named fields'() {
			$mol_assert_equal( expr( '$bog_wire_parse_item{ sku, qty: n + 1 }' ), '($bog_wire_parse_item sku qty:(+ n 1))' )
		},

		'members'() {
			const source = [
				'object $bog_wire_parse_x {',
				'	sku: text',
				'	solid items( next?: list $bog_wire_parse_item ) { return next ?? [] }',
				'	qty( sku: text ): int { return 0 }',
				'	total() { return 1 }',
				'	solid ids( next?: list text ) {',
				'		return next ?? []',
				'	}',
				'	action add( sku: text, n: int ) {',
				'		items( [] )',
				'		cart.set( sku, n )',
				'	}',
				'}',
			].join( '\n' )
			$mol_assert_equal( $bog_wire_ast_dump( $bog_wire_parse( source ) ), [
				'(object $bog_wire_parse_x',
				'	(abstract sku text)',
				'	(memo solid items (next?: list $bog_wire_parse_item) (?? next []))',
				'	(memo qty (sku: text) : int 0)',
				'	(memo total 1)',
				'	(memo solid ids (next?: list text) (?? next []))',
				'	(action add (sku: text, n: int) (call items []) (call (. cart set) sku n)))',
			].join( '\n' ) )
		},

		'if in action'() {
			const source = [
				'object $bog_wire_parse_x {',
				'	action pick( n: int ) {',
				'		if n > 1 {',
				'			print( "many" )',
				'			done()',
				'		} else if n == 1 {',
				'			print( "one" )',
				'		} else {',
				'			print( "none" )',
				'		}',
				'		if ok {',
				'		}',
				'		if ( a ) { b() }',
				'	}',
				'}',
			].join( '\n' )
			$mol_assert_equal( $bog_wire_ast_dump( $bog_wire_parse( source ) ), [
				'(object $bog_wire_parse_x',
				'	(action pick (n: int) (if (> n 1) ((call print "many") (call done)) ((if (== n 1) ((call print "one")) ((call print "none"))))) (if ok ()) (if a ((call b)))))',
			].join( '\n' ) )
		},

		'if condition ends before {'() {
			const source = [
				'object $bog_wire_parse_x {',
				'	action pick() {',
				'		if x == $bog_wire_parse_rec { print( "rec" ) }',
				'		if ( a == $bog_wire_parse_y{ f: 1 } ) { print( "y" ) }',
				'		if has( $bog_wire_parse_y{ f } ) && [ $bog_wire_parse_y{ f } ] != [] { done() }',
				'	}',
				'}',
			].join( '\n' )
			$mol_assert_equal( $bog_wire_ast_dump( $bog_wire_parse( source ) ), [
				'(object $bog_wire_parse_x',
				'	(action pick () (if (== x $bog_wire_parse_rec) ((call print "rec"))) (if (== a ($bog_wire_parse_y f:1)) ((call print "y"))) (if (&& (call has ($bog_wire_parse_y f)) (!= [($bog_wire_parse_y f)] [])) ((call done)))))',
			].join( '\n' ) )
		},

		'keywords as names where place is unambiguous'() {
			const source = [
				'type $bog_wire_parse_node {',
				'	type: text',
				'	if: int, solid: bool',
				'}',
				'object $bog_wire_parse_x {',
				'	solid: text',
				'	action: int',
				'	type( object: int, if: text, action?: bool ) { return $bog_wire_parse_node{ type: object.type, if: action, solid } }',
				'	solid return() { return self.if.else }',
				'	action action( type: int ) {',
				'		solid( type )',
				'		x.action( $bog_wire_parse_y{ type <= object } )',
				'	}',
				'}',
			].join( '\n' )
			$mol_assert_equal( $bog_wire_ast_dump( $bog_wire_parse( source ) ), [
				'(type $bog_wire_parse_node (type text) (if int) (solid bool))',
				'(object $bog_wire_parse_x',
				'	(abstract solid text)',
				'	(abstract action int)',
				'	(memo type (object: int, if: text, action?: bool) ($bog_wire_parse_node type:(. object type) if:action solid))',
				'	(memo solid return (. (. self if) else))',
				'	(action action (type: int) (call solid type) (call (. x action) ($bog_wire_parse_y type<=object))))',
			].join( '\n' ) )
		},

		'keywords where place is ambiguous'() {
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\te( if: int ) { return if }\n}' ), "'if' is a keyword, it can't be a value here 2:24" )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\te() { return $bog_wire_parse_y{ none } }\n}' ), "'none' is a keyword, it can't be a value here 2:34" )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\taction a() {\n\t\treturn( 1 )\n\t}\n}' ), "'return' is a keyword, it can't be a value here 3:3" )
		},

		'record type'() {
			$mol_assert_equal( $bog_wire_ast_dump( $bog_wire_parse( 'type $bog_wire_parse_item {\n\tsku: text\n\tqty: int?\n}' ) ), '(type $bog_wire_parse_item (sku text) (qty int?))' )
		},

		'syntax errors point to place'() {
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\tsku\n}' ), 'Expected { 3:1' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\tsolid sku: text\n}' ), 'Expected { 3:1' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\ttotal = 1\n}' ), 'Write the body: { return … } 2:8' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\te() { return $bog_wire_parse_y( 1 ) }\n}' ), 'Objects take no arguments, bind properties with <= 2:34' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\te( next?: int, a: int ) { return 1 }\n}' ), 'Only the last param can be next 2:5' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\te() { return "a{b c}" }\n}' ), 'Expected } 2:20' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\te() { return "a\\q" }\n}' ), 'Unknown escape 2:17' )
			$mol_assert_equal( failure( 'thing $bog_wire_parse_x {}' ), 'Expected type or object 1:1' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\taction a() {\n\t\tok ? b() : none\n\t}\n}' ), 'Use if … { … } else { … } for branches in action 3:6' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\taction a() {\n\t\telse { b() }\n\t}\n}' ), 'else without if 3:3' )
			$mol_assert_equal( failure( 'object $bog_wire_parse_x {\n\taction a() {\n\t\tif ok b()\n\t}\n}' ), 'Expected { 3:9' )
		},

	})

}

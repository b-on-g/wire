namespace $ {

	function errors( name: string ) {
		const check = new $bog_wire_check([ $bog_wire_parse( $bog_wire_check_cases[ name ].join( '\n' ) ) ])
		return check.errors.map( error => `${ error.reason } @${ error.span.row }` )
	}

	$mol_test({

		'clean program has no errors'() {
			$mol_assert_equal( errors( 'clean program has no errors' ), [] )
		},

		'memo can not write state'() {
			$mol_assert_equal( errors( 'memo can not write state' ), [ 'Write to items is allowed only in action @6' ] )
		},

		'memo can not call action'() {
			$mol_assert_equal( errors( 'memo can not call action' ), [ "Action reset can't be called from memo @6" ] )
		},

		'memo can not assert'() {
			$mol_assert_equal( errors( 'memo can not assert' ), [ 'assert is allowed only in action @6' ] )
		},

		'action statement must have effect'() {
			$mol_assert_equal( errors( 'action statement must have effect' ), [ 'Statement must write state, call action or assert @7' ] )
		},

		'abstract property must be bound'() {
			$mol_assert_equal( errors( 'abstract property must be bound' ), [
				'Property sku is not bound @7',
				'Expected text, got int @8',
				'$bog_wire_check_item has no property label to bind @9',
			] )
		},

		'abstract property takes same name from owner'() {
			$mol_assert_equal( errors( 'abstract property takes same name from owner' ), [
				'Expected text for sku, got int @14',
			] )
		},

		'keyed method reading only params is pure'() {
			const module = $bog_wire_parse( [
				'type $bog_wire_check_pair {',
				'	id: text',
				'	qty: int',
				'}',
				'object $bog_wire_check_x {',
				'	solid base( next?: int ) { return next ?? 1 }',
				'	id_of( pair: $bog_wire_check_pair ) { return pair.id }',
				'	twice( n: int ) { return n * 2 }',
				'	shifted( n: int ) { return n + base }',
				'	wrapped( n: int ) { return $bog_wire_check_pair{ id: "x", qty: n } }',
				'	total() { return base * 2 }',
				'}',
			].join( '\n' ) )
			const check = new $bog_wire_check([ module ])
			$mol_assert_equal( check.errors.length, 0 )

			const owner = module.decls.find( decl => decl.kind === 'object' )!
			if( owner.kind !== 'object' ) return
			const pure = owner.members.filter( member => check.pure( member ) ).map( member => member.name )
			$mol_assert_equal( pure, [ 'id_of', 'twice', 'wrapped' ] )
		},

		'same name in param and method needs explicit bind'() {
			$mol_assert_equal( errors( 'same name in param and method needs explicit bind' ), [
				'Both param and method sku fit, bind it with <= @7',
			] )
		},

		'unknown names'() {
			$mol_assert_equal( errors( 'unknown names' ), [
				'Unknown missing @2',
				'Unknown $bog_wire_check_y @3',
				'Unknown $bog_wire_check_z @4',
			] )
		},

		'operand types'() {
			$mol_assert_equal( errors( 'operand types' ), [
				"Can't apply + to int and text @2",
				'int is never none @3',
				"Can't apply * to float and int @4",
				'Expected bool, got int @5',
				'Branches differ: int and text @6',
				"Can't put list int into text @7",
			] )
		},

		'maybe needs ?. and ??'() {
			$mol_assert_equal( errors( 'maybe needs ?. and ??' ), [
				'$bog_wire_check_item? may be none, use ?. @7',
				'text is never none, use . @9',
			] )
		},

		'recursive inference needs declared type'() {
			$mol_assert_equal( errors( 'recursive inference needs declared type' ), [ "Can't infer type of a, declare it @2" ] )
			$mol_assert_equal( errors( 'recursive inference needs declared type 1' ), [] )
		},

		'declared type is checked'() {
			$mol_assert_equal( errors( 'declared type is checked' ), [ 'Expected text, got int @2' ] )
		},

		'list operations take methods'() {
			$mol_assert_equal( errors( 'list operations take methods' ), [
				'label takes text, list has int @9',
				'pair must take one key @10',
				'Expected method, got int @11',
				'Expected int, got text @12',
				'Expected int, got text @13',
				'List has no reduce @14',
			] )
		},

		'filter, any and all take method returning bool'() {
			$mol_assert_equal( errors( 'filter, any and all take method returning bool' ), [
				'twice returns int, filter needs bool @8',
				'named takes text, list has int @9',
				'all takes 1 args @10',
				"Can't apply + to bool and int @11",
			] )
		},

		'list get gives maybe and at gives item'() {
			$mol_assert_equal( errors( 'list get gives maybe and at gives item' ), [
				'Expected int, got text @4',
				'get takes 1 args @5',
				"Can't apply + to int? and int @6",
				'Expected int, got text @8',
			] )
		},

		'method call through ?.'() {
			$mol_assert_equal( errors( 'method call through ?.' ), [
				'list int is never none, use . @12',
				'List has no reduce @13',
				"Can't apply + to int? and int @14",
				'list int? may be none @15',
				"Can't call run through ?. @17",
			] )
		},

		'records need all fields'() {
			$mol_assert_equal( errors( 'records need all fields' ), [
				'Field qty is not set @8',
				'Record $bog_wire_check_item takes fields, not binds @9',
			] )
		},

		'fail never returns and failed catches into text?'() {
			$mol_assert_equal( errors( 'fail never returns and failed catches into text?' ), [
				'Expected text, got int @16',
				'Expected value, got $bog_wire_check_x.step @17',
				'Statement must write state, call action or assert @20',
			] )
		},

		'record may contain itself only through list, dict or maybe'() {
			$mol_assert_equal( errors( 'record may contain itself only through list, dict or maybe' ), [
				'$bog_wire_check_loop contains itself, put it in list, dict or ? @6',
				'$bog_wire_check_a contains itself, put it in list, dict or ? @7',
				'$bog_wire_check_b contains itself, put it in list, dict or ? @8',
			] )
		},

		'keyed call arity'() {
			$mol_assert_equal( errors( 'keyed call arity' ), [
				'twice takes 1 args @7',
				'twice takes 1 args @8',
			] )
		},

		'print, after and join'() {
			$mol_assert_equal( errors( 'print, after and join' ), [
				'after is allowed only in action @7',
				'Expected text, got int @13',
				'twice is not an action @14',
				'Action wrong_args for after must take no params @15',
				"Can't join list int @16",
			] )
		},

		'stdin and branches in actions'() {
			$mol_assert_equal( errors( 'stdin and branches in actions' ), [
				'Expected int, got text @9',
				'Expected bool, got int @24',
				'Statement must write state, call action or assert @27',
				'Statement must write state, call action or assert @29',
				'Expected text, got list int @32',
			] )
		},

		'file reads in memo, write and exec only in action'() {
			$mol_assert_equal( errors( 'file reads in memo, write and exec only in action' ), [
				'write is allowed only in action @3',
				'exec is allowed only in action @4',
				'Expected text, got int @5',
				'Expected text, got int @7',
				'Expected list text, got text @8',
			] )
		},

		'fold takes pure method with accumulator and item'() {
			$mol_assert_equal( errors( 'fold takes pure method with accumulator and item' ), [
				'reads must read only its params @10',
				'short must take accumulator and item @11',
				'add takes int, list has text @12',
				'Expected int, got text @13',
				'Expected text, got int @14',
				'wrong returns text, accumulator is int @15',
			] )
		},

		'dict keys, values and operations'() {
			$mol_assert_equal( errors( 'dict keys, values and operations' ), [
				'Dict key must be int or text, got float @5',
				'Dict key must be int or text, got float @6',
				'Expected text, got int @7',
				'Expected int, got text @8',
				'Expected text, got int @9',
				'Dict has no clear @10',
				'Expected text, got int @12',
				'drop takes 1 args @13',
				'Dict has no values @14',
			] )
		},

		'pure method may call pure methods of its owner'() {
			$mol_assert_equal( errors( 'pure method may call pure methods of its owner' ), [
				'unmapped must read only its params @12',
				'bad must read only its params @14',
			] )
		},

		'duplicates'() {
			$mol_assert_equal( errors( 'duplicates' ), [
				'$bog_wire_check_x is already declared @5',
				'a is already declared @3',
			] )
		},

	})

}

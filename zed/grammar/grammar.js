/// <reference types="tree-sitter-cli/dsl" />

const PREC = {
	entries: -2,
	ternary: 1,
	coalesce: 2,
	or: 3,
	and: 4,
	equal: 5,
	compare: 6,
	add: 7,
	mul: 8,
	unary: 9,
	postfix: 10,
}

const comma = rule => optional( seq( rule, repeat( seq( ',', rule ) ), optional( ',' ) ) )

module.exports = grammar({

	name: 'wire',

	word: $ => $.identifier,

	extras: $ => [ /\s/ ],


	rules: {

		source_file: $ => repeat( choice( $.type_declaration, $.object_declaration ) ),

		type_declaration: $ => seq(
			'type',
			field( 'name', $.fqn ),
			'{',
			repeat( seq( $.field_declaration, optional( ',' ) ) ),
			'}',
		),

		field_declaration: $ => seq(
			field( 'name', $._name ),
			':',
			field( 'type', $._type ),
		),

		object_declaration: $ => seq(
			'object',
			field( 'name', $.fqn ),
			'{',
			repeat( choice( $.action_definition, $.method_definition, $.property_declaration ) ),
			'}',
		),

		action_definition: $ => seq(
			'action',
			field( 'name', $._name ),
			field( 'parameters', $.parameters ),
			field( 'body', $.block ),
		),

		method_definition: $ => seq(
			optional( $.solid ),
			field( 'name', $._name ),
			optional( field( 'parameters', $.parameters ) ),
			optional( seq( ':', field( 'type', $._type ) ) ),
			'{',
			$.return_statement,
			'}',
		),

		solid: $ => 'solid',

		property_declaration: $ => seq(
			field( 'name', $._name ),
			':',
			field( 'type', $._type ),
		),

		parameters: $ => seq( '(', comma( $.parameter ), ')' ),

		parameter: $ => seq(
			field( 'name', $._name ),
			optional( alias( '?', $.next_marker ) ),
			':',
			field( 'type', $._type ),
		),

		return_statement: $ => seq( 'return', $._expression ),

		block: $ => seq( '{', repeat( $._statement ), '}' ),

		_statement: $ => choice( $.if_statement, prec( -1, $._operand ) ),

		if_statement: $ => seq(
			'if',
			field( 'condition', $._expression ),
			field( 'consequence', $.block ),
			optional( seq( 'else', field( 'alternative', choice( $.block, $.if_statement ) ) ) ),
		),

		_type: $ => choice(
			$.primitive_type,
			$.list_type,
			$.dict_type,
			$.maybe_type,
			alias( $.fqn, $.type_reference ),
		),

		primitive_type: $ => choice( 'int', 'float', 'bool', 'text' ),

		list_type: $ => prec.right( seq( 'list', field( 'item', $._type ) ) ),

		dict_type: $ => prec.right( seq( 'dict', field( 'key', $._type ), field( 'item', $._type ) ) ),

		maybe_type: $ => prec.left( seq( $._type, '?' ) ),

		_expression: $ => choice( $.ternary_expression, $._operand ),

		_operand: $ => choice(
			$.binary_expression,
			$.unary_expression,
			$.call_expression,
			$.member_expression,
			$.parenthesized_expression,
			$.make_expression,
			$.list,
			$.dict,
			$.string,
			$.number,
			$.true,
			$.false,
			$.none,
			$.self,
			$.fqn,
			$._value_name,
		),

		ternary_expression: $ => prec.right( PREC.ternary, seq(
			field( 'condition', $._expression ),
			'?',
			field( 'consequence', $._expression ),
			':',
			field( 'alternative', $._expression ),
		) ),

		binary_expression: $ => choice(
			...[
				[ '??', PREC.coalesce ],
				[ '||', PREC.or ],
				[ '&&', PREC.and ],
				[ '==', PREC.equal ],
				[ '!=', PREC.equal ],
				[ '<', PREC.compare ],
				[ '<=', PREC.compare ],
				[ '>', PREC.compare ],
				[ '>=', PREC.compare ],
				[ '+', PREC.add ],
				[ '-', PREC.add ],
				[ '*', PREC.mul ],
				[ '/', PREC.mul ],
				[ '%', PREC.mul ],
			].map( ([ op, level ]) => prec.left( level, seq(
				field( 'left', $._expression ),
				field( 'operator', op ),
				field( 'right', $._expression ),
			) ) ),
		),

		unary_expression: $ => prec( PREC.unary, seq(
			field( 'operator', choice( '-', '!' ) ),
			field( 'argument', $._expression ),
		) ),

		call_expression: $ => prec( PREC.postfix, seq(
			field( 'function', $._expression ),
			field( 'arguments', $.arguments ),
		) ),

		arguments: $ => seq( '(', comma( $._expression ), ')' ),

		member_expression: $ => prec( PREC.postfix, seq(
			field( 'object', $._expression ),
			choice( '.', '?.' ),
			field( 'property', $._name ),
		) ),

		parenthesized_expression: $ => seq( '(', $._expression, ')' ),

		make_expression: $ => choice(
			prec( PREC.postfix, seq( field( 'type', $.fqn ), '(', ')' ) ),
			prec( PREC.entries, seq( field( 'type', $.fqn ), field( 'entries', $.entries ) ) ),
		),

		entries: $ => seq( '{', repeat( seq( $._entry, optional( ',' ) ) ), '}' ),

		_entry: $ => choice( $.binding, $.field_entry, $.shorthand_entry ),

		binding: $ => seq( field( 'name', $._name ), '<=', field( 'value', $._expression ) ),

		field_entry: $ => seq( field( 'name', $._name ), ':', field( 'value', $._expression ) ),

		shorthand_entry: $ => field( 'name', $._value_name ),

		list: $ => seq( '[', comma( choice( $._expression, $.spread ) ), ']' ),

		spread: $ => seq( '...', $._expression ),

		dict: $ => seq(
			'[',
			choice(
				':',
				seq( $.dict_entry, repeat( seq( ',', $.dict_entry ) ), optional( ',' ) ),
			),
			']',
		),

		dict_entry: $ => seq( field( 'key', $._expression ), ':', field( 'value', $._expression ) ),

		string: $ => seq(
			'"',
			repeat( choice(
				$.string_content,
				$.escape_sequence,
				$.interpolation,
			) ),
			token.immediate( '"' ),
		),

		string_content: $ => token.immediate( prec( 1, /[^"\\{}\n]+/ ) ),

		escape_sequence: $ => token.immediate( /\\[{}"\\nrt]/ ),

		interpolation: $ => seq( token.immediate( '{' ), $._expression, '}' ),

		number: $ => /[0-9]+(\.[0-9]+)?/,

		true: $ => 'true',

		false: $ => 'false',

		none: $ => 'none',

		self: $ => 'self',

		fqn: $ => /\$[A-Za-z0-9_]+/,

		_name: $ => choice( $.identifier, alias( choice( 'type', 'object', 'action', 'solid', 'return', 'if', 'else', 'true', 'false', 'none', 'self', 'int', 'float', 'bool', 'text', 'list', 'dict' ), $.identifier ) ),

		_value_name: $ => choice( $.identifier, alias( choice( 'type', 'object', 'action', 'solid', 'int', 'float', 'bool', 'text', 'list', 'dict' ), $.identifier ) ),

		identifier: $ => /[A-Za-z_][A-Za-z0-9_]*/,

	},

})

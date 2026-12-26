(identifier) @variable

[
	"("
	")"
	"["
	"]"
	"{"
	"}"
] @punctuation.bracket

[
	","
	"."
	":"
] @punctuation.delimiter

[
	"??"
	"||"
	"&&"
	"=="
	"!="
	"<"
	"<="
	">"
	">="
	"+"
	"-"
	"*"
	"/"
	"%"
	"!"
	"?"
	"?."
	"..."
] @operator

[
	"type"
	"object"
	"action"
	"return"
	"if"
	"else"
] @keyword

(solid) @keyword

(fqn) @type

(type_reference) @type

(primitive_type) @type.builtin

[
	"list"
	"dict"
] @type.builtin

(make_expression
	type: (fqn) @constructor)

(member_expression
	property: (identifier) @property)

(property_declaration
	name: (identifier) @property)

(field_declaration
	name: (identifier) @property)

(binding
	name: (identifier) @property)

(binding
	"<=" @keyword.operator)

(field_entry
	name: (identifier) @property)

(shorthand_entry
	name: (identifier) @property)

(parameter
	name: (identifier) @variable.parameter)

(next_marker) @keyword.modifier

(action_definition
	name: (identifier) @function)

(method_definition
	name: (identifier) @function)

(call_expression
	function: (identifier) @function)

(call_expression
	function: (member_expression
		property: (identifier) @function.method))

((call_expression
	function: (identifier) @function.builtin)
	(#match? @function.builtin "^(print|after|assert|fail|failed|stdin|file|write|exec|serve|respond|request_[a-z_]+)$"))

(self) @variable.special

(none) @constant.builtin

[
	(true)
	(false)
] @boolean

(number) @number

(string) @string

(string_content) @string

(escape_sequence) @string.escape

(interpolation
	"{" @punctuation.special
	"}" @punctuation.special)

(interpolation
	(identifier) @variable)

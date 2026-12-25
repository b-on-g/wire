(type_declaration
	"type" @context
	name: (fqn) @name) @item

(object_declaration
	"object" @context
	name: (fqn) @name) @item

(field_declaration
	name: (identifier) @name) @item

(property_declaration
	name: (identifier) @name) @item

(method_definition
	(solid)? @context
	name: (identifier) @name
	parameters: (parameters)? @context.extra) @item

(action_definition
	"action" @context
	name: (identifier) @name
	parameters: (parameters) @context.extra) @item

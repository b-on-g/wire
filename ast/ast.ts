namespace $ {

	export type $wire_ast_type =
		| { kind: 'prim', name: 'int' | 'float' | 'bool' | 'text', span: $mol_span }
		| { kind: 'ref', name: string, span: $mol_span }
		| { kind: 'list', item: $wire_ast_type, span: $mol_span }
		| { kind: 'maybe', item: $wire_ast_type, span: $mol_span }
		| { kind: 'dict', key: $wire_ast_type, item: $wire_ast_type, span: $mol_span }

	export type $wire_ast_entry = {
		kind: 'bind' | 'field' | 'short'
		name: string
		value: $wire_ast_expr | null
		span: $mol_span
	}

	export type $wire_ast_expr =
		| { kind: 'number', value: number, float: boolean, span: $mol_span }
		| { kind: 'text', parts: ( string | $wire_ast_expr )[], span: $mol_span }
		| { kind: 'bool', value: boolean, span: $mol_span }
		| { kind: 'none', span: $mol_span }
		| { kind: 'name', name: string, span: $mol_span }
		| { kind: 'list', items: $wire_ast_expr[], span: $mol_span }
		| { kind: 'dict', entries: { key: $wire_ast_expr, value: $wire_ast_expr }[], span: $mol_span }
		| { kind: 'spread', value: $wire_ast_expr, span: $mol_span }
		| { kind: 'make', type: string, entries: $wire_ast_entry[], span: $mol_span }
		| { kind: 'call', callee: $wire_ast_expr, args: $wire_ast_expr[], span: $mol_span }
		| { kind: 'field', target: $wire_ast_expr, name: string, maybe: boolean, span: $mol_span }
		| { kind: 'unary', op: string, value: $wire_ast_expr, span: $mol_span }
		| { kind: 'binary', op: string, left: $wire_ast_expr, right: $wire_ast_expr, span: $mol_span }
		| { kind: 'cond', test: $wire_ast_expr, then: $wire_ast_expr, else: $wire_ast_expr, span: $mol_span }

	export type $wire_ast_stmt =
		| $wire_ast_expr
		| { kind: 'if', test: $wire_ast_expr, then: $wire_ast_stmt[], else: $wire_ast_stmt[], span: $mol_span }

	export type $wire_ast_param = {
		name: string
		type: $wire_ast_type
		next: boolean
		span: $mol_span
	}

	export type $wire_ast_member =
		| {
			kind: 'memo'
			name: string
			solid: boolean
			params: $wire_ast_param[]
			type: $wire_ast_type | null
			body: $wire_ast_expr
			span: $mol_span
		}
		| {
			kind: 'action'
			name: string
			params: $wire_ast_param[]
			body: $wire_ast_stmt[]
			span: $mol_span
		}
		| {
			kind: 'foreign'
			name: string
			effect: boolean
			params: $wire_ast_param[]
			type: $wire_ast_type | null
			span: $mol_span
		}
		| {
			kind: 'abstract'
			name: string
			type: $wire_ast_type
			span: $mol_span
		}

	export type $wire_ast_field = {
		name: string
		type: $wire_ast_type
		span: $mol_span
	}

	export type $wire_ast_decl =
		| { kind: 'record', name: string, fields: $wire_ast_field[], span: $mol_span }
		| { kind: 'object', name: string, members: $wire_ast_member[], span: $mol_span }

	export type $wire_ast_module = {
		uri: string
		decls: $wire_ast_decl[]
	}

}

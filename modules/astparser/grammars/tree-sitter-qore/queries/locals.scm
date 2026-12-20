; Scope and local variable queries for Qore
;
; Copyright (C) 2026 Qore Technologies, s.r.o.

; ==================== Scopes ====================

[
  (source_file)
  (namespace_declaration)
  (class_declaration)
  (function_declaration)
  (method_declaration)
  (constructor_declaration)
  (destructor_declaration)
  (copy_method)
  (closure_expression)
  (block)
  (for_statement)
  (foreach_statement)
  (catch_clause)
  (context_statement)
  (summarize_statement)
] @local.scope

; ==================== Definitions ====================

(namespace_declaration
  name: (_) @local.definition.namespace)

(class_declaration
  name: (_) @local.definition.type)

(hashdecl_declaration
  name: (_) @local.definition.type)

(enum_declaration
  name: (_) @local.definition.type)

(typedef_declaration
  name: (_) @local.definition.type)

(type_parameter
  name: (identifier) @local.definition.type)

(function_declaration
  name: (_) @local.definition.function)

(method_declaration
  name: (_) @local.definition.method)

(parameter
  name: (identifier) @local.definition.parameter)

(catch_clause
  parameter: (identifier) @local.definition.parameter)

(variable_declarator
  name: (identifier) @local.definition.var)

(constant_declaration
  name: (_) @local.definition.constant)

(member_declaration
  name: (identifier) @local.definition.field)

(hashdecl_member
  name: (identifier) @local.definition.field)

(enum_member
  name: (identifier) @local.definition.constant)

; ==================== References ====================

(identifier) @local.reference
(variable_name) @local.reference

; Textobject queries for Qore
;
; Copyright (C) 2026 Qore Technologies, s.r.o.
;
; Compatible with nvim-treesitter-textobjects and Helix.

; ==================== Functions & methods ====================

(function_declaration
  (block) @function.inner) @function.outer

(method_declaration
  (block) @function.inner) @function.outer

(constructor_declaration
  (block) @function.inner) @function.outer

(destructor_declaration
  (block) @function.inner) @function.outer

(copy_method
  (block) @function.inner) @function.outer

(closure_expression
  (block) @function.inner) @function.outer

; ==================== Classes & types ====================

(class_declaration) @class.outer
(hashdecl_declaration) @class.outer
(enum_declaration) @class.outer
(namespace_declaration) @class.outer

; ==================== Parameters & arguments ====================

(parameter) @parameter.inner @parameter.outer

(argument_list
  (_) @parameter.inner @parameter.outer)

; ==================== Control flow ====================

(if_statement
  consequence: (_) @conditional.inner) @conditional.outer

(switch_statement) @conditional.outer

(while_statement
  body: (_) @loop.inner) @loop.outer

(do_while_statement
  body: (_) @loop.inner) @loop.outer

(for_statement
  body: (_) @loop.inner) @loop.outer

(foreach_statement
  body: (_) @loop.inner) @loop.outer

; ==================== Calls & comments ====================

(call_expression
  (argument_list) @call.inner) @call.outer

[
  (comment)
  (line_comment)
] @comment.outer

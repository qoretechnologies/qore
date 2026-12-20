; Indentation queries for Qore
;
; Copyright (C) 2026 Qore Technologies, s.r.o.
;
; Capture names follow standard nvim-treesitter / Helix conventions.

[
  (block)
  (class_declaration)
  (namespace_declaration)
  (hashdecl_declaration)
  (enum_declaration)
  (module_declaration)
  (member_group)
  (switch_statement)
  (hash_literal)
  (paren_hash_literal)
  (list_literal)
  (parameter_list)
  (argument_list)
  (parenthesized_expression)
] @indent.begin

[
  (switch_case)
  (default_case)
] @indent.begin

[
  "}"
  ")"
  "]"
] @indent.branch

[
  "}"
  ")"
  "]"
] @indent.end

(switch_case "case" @indent.branch)
(default_case "default" @indent.branch)

[
  (comment)
  (line_comment)
  (string)
] @indent.auto

[
  (parse_directive)
  (conditional_directive)
] @indent.ignore

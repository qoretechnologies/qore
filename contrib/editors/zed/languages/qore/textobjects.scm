(function_declaration
  (block "{" (_)* @function.inside "}")) @function.around
(method_declaration
  (block "{" (_)* @function.inside "}")) @function.around
(constructor_declaration
  (block "{" (_)* @function.inside "}")) @function.around
(destructor_declaration
  (block "{" (_)* @function.inside "}")) @function.around
(copy_method
  (block "{" (_)* @function.inside "}")) @function.around
(closure_expression
  (block "{" (_)* @function.inside "}")) @function.around

(class_declaration "{" (_)* @class.inside "}") @class.around
(namespace_declaration "{" (_)* @class.inside "}") @class.around
(hashdecl_declaration "{" (_)* @class.inside "}") @class.around
(enum_declaration "{" (_)* @class.inside "}") @class.around

[(comment) (line_comment)]+ @comment.around

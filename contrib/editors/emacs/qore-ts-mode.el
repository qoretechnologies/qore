;;; qore-ts-mode.el --- Tree-sitter support for Qore -*- lexical-binding: t; -*-

;; Copyright (C) 2026 Qore Technologies, s.r.o.

;; Author: Qore Technologies <info@qore.org>
;; Maintainer: Qore Technologies <info@qore.org>
;; URL: https://github.com/qoretechnologies/qore
;; Version: 1.0.0
;; Package-Requires: ((emacs "29.1"))
;; Keywords: languages qore tree-sitter

;; Permission is hereby granted, free of charge, to any person obtaining a
;; copy of this software and associated documentation files (the "Software"),
;; to deal in the Software without restriction, including without limitation
;; the rights to use, copy, modify, merge, publish, distribute, sublicense,
;; and/or sell copies of the Software, and to permit persons to whom the
;; Software is furnished to do so, subject to the following conditions:
;;
;; The above copyright notice and this permission notice shall be included in
;; all copies or substantial portions of the Software.
;;
;; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
;; IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
;; FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
;; AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
;; LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
;; FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
;; DEALINGS IN THE SOFTWARE.

;;; Commentary:

;; Major mode for editing Qore source files using Emacs 29+'s built-in
;; tree-sitter (`treesit') library, with automatic LSP registration for QLS
;; (`qls') in both `eglot' and `lsp-mode'.
;;
;; Quick start:
;;   1. Add this directory to `load-path' and `(require 'qore-ts-mode)'.
;;   2. Run `M-x qore-ts-mode-install-grammar' once to build the
;;      `tree-sitter-qore' grammar from
;;      https://github.com/qoretechnologies/tree-sitter-qore.
;;   3. Optionally enable `eglot-ensure' or `lsp-deferred' in
;;      `qore-ts-mode-hook' for full QLS code intelligence.

;;; Code:

(require 'treesit)
(require 'prog-mode)

(declare-function treesit-parser-create "treesit.c")
(declare-function treesit-node-child-by-field-name "treesit.c")
(declare-function treesit-node-text "treesit.c")
(declare-function treesit-node-type "treesit.c")
(declare-function eglot-ensure "eglot")
(declare-function lsp-register-client "ext:lsp-mode")
(declare-function make-lsp-client "ext:lsp-mode")
(declare-function lsp-stdio-connection "ext:lsp-mode")
(declare-function lsp-activate-on "ext:lsp-mode")
(defvar eglot-server-programs)
(defvar lsp-language-id-configuration)

(defgroup qore-ts nil
  "Major mode for editing Qore code using tree-sitter."
  :prefix "qore-ts-"
  :group 'languages)

(defcustom qore-ts-mode-indent-offset 4
  "Number of spaces for each indentation step in `qore-ts-mode'."
  :type 'integer
  :safe #'integerp
  :group 'qore-ts)

(defcustom qore-ts-mode-qls-command '("qls")
  "Command and arguments used to launch the Qore Language Server (QLS)."
  :type '(repeat string)
  :group 'qore-ts)

(defcustom qore-ts-mode-auto-eglot t
  "When non-nil, automatically start `eglot' in interactive `qore-ts-mode' buffers.
Only activates when the QLS executable in `qore-ts-mode-qls-command' is found
on `exec-path' and the buffer is visiting a file."
  :type 'boolean
  :group 'qore-ts)

(defcustom qore-ts-mode-grammar-url
  "https://github.com/qoretechnologies/tree-sitter-qore"
  "Git repository URL for the `tree-sitter-qore' grammar."
  :type 'string
  :group 'qore-ts)

(defvar qore-ts-mode--syntax-table
  (let ((table (make-syntax-table)))
    ;; # starts a line comment; /* ... */ is a C-style block comment
    (modify-syntax-entry ?#  "< b" table)
    (modify-syntax-entry ?\n "> b" table)
    (modify-syntax-entry ?/  ". 124" table)
    (modify-syntax-entry ?*  ". 23b" table)
    ;; Strings
    (modify-syntax-entry ?\" "\"" table)
    (modify-syntax-entry ?'  "\"" table)
    (modify-syntax-entry ?\\ "\\" table)
    ;; Operators and punctuation
    (modify-syntax-entry ?+  "." table)
    (modify-syntax-entry ?-  "." table)
    (modify-syntax-entry ?=  "." table)
    (modify-syntax-entry ?%  "." table)
    (modify-syntax-entry ?<  "." table)
    (modify-syntax-entry ?>  "." table)
    (modify-syntax-entry ?&  "." table)
    (modify-syntax-entry ?|  "." table)
    (modify-syntax-entry ?$  "_" table)
    (modify-syntax-entry ?_  "_" table)
    (modify-syntax-entry ?@  "_" table)
    table)
  "Syntax table for `qore-ts-mode'.")

(defvar qore-ts-mode--builtin-simple-types
  '("int" "float" "number" "bool" "char" "string" "date" "binary" "hash"
    "list" "object" "code" "reference" "nothing" "any" "auto" "data"
    "softint" "softfloat" "softnumber" "softbool" "softchar" "softstring"
    "softdate" "softlist" "timeout")
  "Builtin simple type names in Qore.")

(defvar qore-ts-mode--builtin-complex-types
  '("hash" "list" "softlist" "enum" "reference" "object" "date"
    "absolute" "relative" "union" "code")
  "Builtin parameterized type names in Qore.")

(defvar qore-ts-mode--keywords
  '("if" "else" "switch" "case" "default"
    "while" "do" "for" "foreach" "break" "continue"
    "return" "thread_exit"
    "try" "catch" "throw" "rethrow" "on_exit" "on_success" "on_error"
    "sub" "returns"
    "class" "namespace" "hashdecl" "typedef" "enum" "module" "inherits"
    "abstract" "final" "@override" "static" "synchronized" "deprecated"
    "transient" "public" "private" "private:internal" "private:hierarchy"
    "const" "our" "my" "thread_local" "reexport"
    "new" "cast" "background" "delete" "remove" "exists" "elements" "keys"
    "shift" "pop" "chomp" "trim" "push" "unshift" "splice" "extract"
    "map" "select" "foldl" "foldr" "find" "in" "where" "iterate"
    "instanceof" "not" "and" "or" "first" "any" "all" "count" "take"
    "drop" "takewhile" "takeuntil"
    "constructor" "destructor" "copy" "context" "summarize" "by"
    "sortBy" "sortDescendingBy" "@debug" "@assert" "@discard")
  "Keywords for `qore-ts-mode'.")

(defvar qore-ts-mode--operators
  '("=" "+=" "-=" "*=" "/=" "%=" "&=" "|=" "^=" "<<=" ">>=" ":=" "@="
    "==" "!=" "<>" "===" "!==" "<=" ">=" "<=>" "=~" "!~"
    "+" "-" "/" "%" "++" "--" "&&" "||" "!" "~" "&" "|" "^" "<<" ">>"
    "??" "?*" "?:" ".." "\\")
  "Operators for `qore-ts-mode'.")

(defvar qore-ts-mode--font-lock-settings
  (treesit-font-lock-rules
   :language 'qore
   :feature 'comment
   '(((comment) @font-lock-doc-face
      (:match "^/\\*\\*[^/]" @font-lock-doc-face))
     ((line_comment) @font-lock-doc-face
      (:match "^#!" @font-lock-doc-face))
     [(comment) (line_comment)] @font-lock-comment-face)

   :language 'qore
   :feature 'directive
   '([(parse_directive) (conditional_directive)] @font-lock-preprocessor-face)

   :language 'qore
   :feature 'string
   '((string) @font-lock-string-face
     (char_literal) @font-lock-string-face
     (regex) @font-lock-regexp-face
     (backquote_expression) @font-lock-string-face)

   :language 'qore
   :feature 'escape-sequence
   :override t
   '((escape_sequence) @font-lock-escape-face)

   :language 'qore
   :feature 'type
   `((simple_type [,@qore-ts-mode--builtin-simple-types] @font-lock-type-face)
     (complex_type [,@qore-ts-mode--builtin-complex-types] @font-lock-type-face)
     (simple_type [(identifier) (scoped_identifier)] @font-lock-type-face)
     (generic_type base: _ @font-lock-type-face)
     (nullable_type "*" @font-lock-type-face)
     (type "!" @font-lock-type-face)
     (wildcard_type ["?" "extends" "super"] @font-lock-type-face)
     (class_declaration name: _ @font-lock-type-face)
     (hashdecl_declaration name: _ @font-lock-type-face)
     (typedef_declaration name: _ @font-lock-type-face)
     (enum_declaration name: _ @font-lock-type-face)
     (namespace_declaration name: _ @font-lock-type-face)
     (module_declaration name: (identifier) @font-lock-type-face)
     (superclass [(identifier) (scoped_identifier)] @font-lock-type-face)
     (type_parameter name: (identifier) @font-lock-type-face))

   :language 'qore
   :feature 'definition
   '((function_declaration name: (identifier) @font-lock-function-name-face)
     (function_declaration name: (scoped_identifier (identifier) @font-lock-function-name-face :anchor))
     (method_declaration name: (identifier) @font-lock-function-name-face)
     (parameter name: (identifier) @font-lock-variable-name-face)
     (variable_declarator name: (identifier) @font-lock-variable-name-face)
     (constant_declaration name: (_) @font-lock-constant-face)
     (enum_member name: (identifier) @font-lock-constant-face))

   :language 'qore
   :feature 'attribute
   '((class_compatibility_attribute) @font-lock-preprocessor-face
     (callable_attribute name: (identifier) @font-lock-preprocessor-face)
     (callable_attribute value: (identifier) @font-lock-constant-face))

   :language 'qore
   :feature 'property
   '((streaming_keyword_identifier
      ["iterate" "first" "any" "all" "count" "take" "drop" "takewhile" "takeuntil"]
      @font-lock-property-use-face)
     (member_expression member: (identifier) @font-lock-property-use-face)
     (hashdecl_member name: (identifier) @font-lock-property-name-face)
     (member_declaration name: (identifier) @font-lock-property-name-face))

   :language 'qore
   :feature 'keyword
   `([,@qore-ts-mode--keywords] @font-lock-keyword-face
     (find_modifier) @font-lock-keyword-face)

   :language 'qore
   :feature 'number
   '([(integer) (float) (number) (binary) (special_float)
      (relative_date) (date) (time)] @font-lock-number-face)

   :language 'qore
   :feature 'constant
   '([(boolean) (null) (nothing)] @font-lock-constant-face
     ((identifier) @font-lock-constant-face
      (:match "^[A-Z][A-Z0-9_]*[A-Z0-9]$" @font-lock-constant-face)))

   :language 'qore
   :feature 'builtin
   '([(implicit_argument) (last_element_expression) (context_reference)] @font-lock-builtin-face
     ((identifier) @font-lock-builtin-face
      (:equal @font-lock-builtin-face "self"))
     ((call_expression function: (identifier) @font-lock-builtin-face)
      (:match "^\\(int\\|float\\|number\\|bool\\|string\\|date\\|binary\\|hash\\|list\\|softint\\|softfloat\\|softnumber\\|softbool\\|softstring\\|softdate\\|softlist\\)$"
              @font-lock-builtin-face)))

   :language 'qore
   :feature 'function
   '((call_expression function: (identifier) @font-lock-function-call-face)
     (call_expression function: (scoped_identifier (identifier) @font-lock-function-call-face :anchor))
     (call_expression function: (member_expression member: (identifier) @font-lock-function-call-face)))

   :language 'qore
   :feature 'variable
   '((variable_name) @font-lock-variable-use-face
     (named_argument name: (identifier) @font-lock-variable-use-face))

   :language 'qore
   :feature 'operator
   `([,@qore-ts-mode--operators] @font-lock-operator-face)

   :language 'qore
   :feature 'bracket
   '(["(" ")" "[" "]" "{" "}"] @font-lock-bracket-face)

   :language 'qore
   :feature 'delimiter
   '(["," ";" ":" "." "::"] @font-lock-delimiter-face))
  "Tree-sitter font-lock settings for `qore-ts-mode'.")

(defvar qore-ts-mode--indent-rules
  `((qore
     ((parent-is "source_file") column-0 0)
     ((node-is "parse_directive") column-0 0)
     ((node-is "conditional_directive") column-0 0)
     ((node-is "}") parent-bol 0)
     ((node-is ")") parent-bol 0)
     ((node-is "]") parent-bol 0)
     ((node-is "switch_case") parent-bol 0)
     ((node-is "default_case") parent-bol 0)
     ((parent-is "switch_case") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "default_case") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "block") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "class_declaration") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "namespace_declaration") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "hashdecl_declaration") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "enum_declaration") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "module_declaration") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "member_group") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "switch_statement") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "hash_literal") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "paren_hash_literal") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "list_literal") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "parameter_list") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "argument_list") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "parenthesized_expression") parent-bol qore-ts-mode-indent-offset)
     ((parent-is "comment") prev-adaptive-prefix 0)
     (no-node parent-bol 0)))
  "Tree-sitter indentation rules for `qore-ts-mode'.")

(defun qore-ts-mode--defun-name (node)
  "Return the defun name of NODE, or nil if NODE has no name."
  (pcase (treesit-node-type node)
    ((or "class_declaration" "namespace_declaration" "hashdecl_declaration"
         "enum_declaration" "typedef_declaration" "module_declaration"
         "function_declaration" "method_declaration" "constant_declaration")
     (when-let ((name-node (treesit-node-child-by-field-name node "name")))
       (treesit-node-text name-node t)))
    ("constructor_declaration" "constructor")
    ("destructor_declaration" "destructor")
    ("copy_method" "copy")))

;;;###autoload
(defun qore-ts-mode-install-grammar ()
  "Install or rebuild the `tree-sitter-qore' grammar for `treesit'."
  (interactive)
  (let ((treesit-language-source-alist
         (cons `(qore ,qore-ts-mode-grammar-url)
               treesit-language-source-alist)))
    (treesit-install-language-grammar 'qore)))

;;;###autoload
(define-derived-mode qore-ts-mode prog-mode "Qore"
  "Major mode for editing Qore, powered by tree-sitter."
  :group 'qore-ts
  :syntax-table qore-ts-mode--syntax-table

  ;; Comments and whitespace
  (setq-local indent-tabs-mode nil)
  (setq-local comment-start "# ")
  (setq-local comment-end "")
  (setq-local comment-start-skip "\\(?:#+\\|//+\\|/\\*+\\)\\s-*")

  (when (treesit-ready-p 'qore)
    (treesit-parser-create 'qore)

    ;; Font-lock
    (setq-local treesit-font-lock-settings qore-ts-mode--font-lock-settings)
    (setq-local treesit-font-lock-feature-list
                '((comment definition directive)
                  (keyword string type)
                  (attribute builtin constant escape-sequence function number property variable)
                  (bracket delimiter operator)))

    ;; Indentation
    (setq-local treesit-simple-indent-rules qore-ts-mode--indent-rules)

    ;; Navigation & Imenu
    (setq-local treesit-defun-type-regexp
                (rx (or "class_declaration"
                        "namespace_declaration"
                        "hashdecl_declaration"
                        "enum_declaration"
                        "function_declaration"
                        "method_declaration"
                        "constructor_declaration"
                        "destructor_declaration"
                        "copy_method")))
    (setq-local treesit-defun-name-function #'qore-ts-mode--defun-name)

    (setq-local treesit-simple-imenu-settings
                '(("Class" "\\`class_declaration\\'" nil nil)
                  ("Namespace" "\\`namespace_declaration\\'" nil nil)
                  ("Hashdecl" "\\`hashdecl_declaration\\'" nil nil)
                  ("Enum" "\\`enum_declaration\\'" nil nil)
                  ("Function" "\\`function_declaration\\'" nil nil)
                  ("Method" "\\`\\(?:method\\|constructor\\|destructor\\)_declaration\\'" nil nil)
                  ("Constant" "\\`constant_declaration\\'" nil nil)))

    (treesit-major-mode-setup))

  ;; Automatically start built-in Eglot with QLS when visiting a file interactively
  (when (and qore-ts-mode-auto-eglot
             (not noninteractive)
             (buffer-file-name)
             (car qore-ts-mode-qls-command)
             (executable-find (car qore-ts-mode-qls-command))
             (require 'eglot nil t))
    (eglot-ensure)))

;; Register grammar source for `treesit-install-language-grammar'
(with-eval-after-load 'treesit
  (add-to-list 'treesit-language-source-alist
               `(qore ,qore-ts-mode-grammar-url)))

;; Register QLS with built-in Eglot
(with-eval-after-load 'eglot
  (add-to-list 'eglot-server-programs
               `(qore-ts-mode . ,qore-ts-mode-qls-command)))

;; Register QLS with lsp-mode if installed
(with-eval-after-load 'lsp-mode
  (add-to-list 'lsp-language-id-configuration '(qore-ts-mode . "qore"))
  (lsp-register-client
   (make-lsp-client
    :new-connection (lsp-stdio-connection (lambda () qore-ts-mode-qls-command))
    :activation-fn (lsp-activate-on "qore")
    :server-id 'qls)))

;;;###autoload
(add-to-list 'auto-mode-alist
             '("\\.\\(?:q\\|qm\\|qr\\|qtest\\|qc\\|ql\\|qsd\\|qfd\\|qwf\\|qjob\\|qclass\\|qconst\\|qconn\\|qsm\\|qstep\\|qmc\\)\\'"
               . qore-ts-mode))

;;;###autoload
(add-to-list 'interpreter-mode-alist '("qore" . qore-ts-mode))

;; Support Qore files with `# -*- mode: qore; ... -*-' file-local variables
;;;###autoload
(unless (fboundp 'qore-mode)
  (defalias 'qore-mode #'qore-ts-mode))

;;;###autoload
(add-to-list 'major-mode-remap-alist '(qore-mode . qore-ts-mode))

(provide 'qore-ts-mode)

;;; qore-ts-mode.el ends here

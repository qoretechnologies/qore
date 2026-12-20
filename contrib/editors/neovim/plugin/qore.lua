-- Auto-setup Qore tree-sitter highlighting and QLS (LSP) in Neovim
-- Copyright (C) 2026 Qore Technologies, s.r.o.
--
-- Set `vim.g.qore_no_auto_setup = true` before startup if you prefer to call
-- `require("qore").setup({...})` manually with custom options.

if vim.g.loaded_qore or vim.g.qore_no_auto_setup then
  return
end
vim.g.loaded_qore = true

require("qore").setup()

-- Neovim integration for Qore: tree-sitter-qore + QLS (LSP)
-- Copyright (C) 2026 Qore Technologies, s.r.o.

local M = {}

M.defaults = {
  -- URL for tree-sitter-qore grammar
  grammar_url = "https://github.com/qoretechnologies/tree-sitter-qore",
  grammar_branch = "main",
  -- Command to launch Qore Language Server
  qls_cmd = { "qls" },
  -- Root markers for QLS workspace detection
  root_markers = { ".git", "CMakeLists.txt", "qlib" },
  -- Automatically register tree-sitter parser if nvim-treesitter is installed
  treesitter = true,
  -- Automatically configure QLS LSP client
  lsp = true,
  -- Optional on_attach callback for QLS
  on_attach = nil,
  -- Optional capabilities table for QLS
  capabilities = nil,
}

local function setup_treesitter(opts)
  if vim.treesitter and vim.treesitter.language and vim.treesitter.language.register then
    vim.treesitter.language.register("qore", "qore")
  end

  -- Automatically start built-in tree-sitter highlighting on Qore buffers
  -- (works on stock Neovim 0.10+/0.11+ even without nvim-treesitter)
  local group = vim.api.nvim_create_augroup("QoreTreesitter", { clear = true })
  vim.api.nvim_create_autocmd("FileType", {
    group = group,
    pattern = "qore",
    callback = function(args)
      pcall(vim.treesitter.start, args.buf, "qore")
    end,
  })

  local ok, parsers = pcall(require, "nvim-treesitter.parsers")
  if not ok then
    return
  end

  local parser_config = parsers.get_parser_configs and parsers.get_parser_configs() or parsers
  parser_config.qore = {
    install_info = {
      url = opts.grammar_url,
      files = { "src/parser.c", "src/scanner.c" },
      branch = opts.grammar_branch,
      generate_requires_npm = false,
      requires_generate_from_grammar = false,
    },
    filetype = "qore",
  }
end

local function setup_lsp(opts)
  -- Neovim 0.11+ native vim.lsp.config API
  if vim.lsp and vim.lsp.config and vim.lsp.enable then
    vim.lsp.config("qls", {
      cmd = opts.qls_cmd,
      filetypes = { "qore" },
      root_markers = opts.root_markers,
      on_attach = opts.on_attach,
      capabilities = opts.capabilities,
    })
    vim.lsp.enable("qls")
    return
  end

  -- Fallback for Neovim 0.10 with nvim-lspconfig
  local ok_lsp, lspconfig = pcall(require, "lspconfig")
  local ok_cfg, configs = pcall(require, "lspconfig.configs")
  if ok_lsp and ok_cfg then
    if not configs.qls then
      configs.qls = {
        default_config = {
          cmd = opts.qls_cmd,
          filetypes = { "qore" },
          root_dir = lspconfig.util.root_pattern(unpack(opts.root_markers)),
          single_file_support = true,
        },
      }
    end
    lspconfig.qls.setup({
      on_attach = opts.on_attach,
      capabilities = opts.capabilities,
    })
  end
end

function M.setup(user_opts)
  local opts = vim.tbl_deep_extend("force", {}, M.defaults, user_opts or {})
  if opts.treesitter then
    setup_treesitter(opts)
  end
  if opts.lsp then
    setup_lsp(opts)
  end
end

return M

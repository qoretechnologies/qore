-- Filetype detection for Qore in Neovim
-- Copyright (C) 2026 Qore Technologies, s.r.o.

vim.filetype.add({
  extension = {
    q = "qore",
    qm = "qore",
    qr = "qore",
    qtest = "qore",
    qc = "qore",
    ql = "qore",
    qsd = "qore",
    qfd = "qore",
    qwf = "qore",
    qjob = "qore",
    qclass = "qore",
    qconst = "qore",
    qconn = "qore",
    qsm = "qore",
    qstep = "qore",
    qmc = "qore",
  },
  pattern = {
    [".*"] = {
      function(_, bufnr)
        local first_line = vim.api.nvim_buf_get_lines(bufnr, 0, 1, false)[1] or ""
        if first_line:match("^#!.*qore") then
          return "qore"
        end
      end,
    },
  },
})

# Helix Support for Qore (Tree-sitter + QLS)

## Setup

1. Merge [languages.toml](languages.toml) into `~/.config/helix/languages.toml`.
2. Copy or symlink the tree-sitter queries:

```bash
mkdir -p ~/.config/helix/runtime/queries
ln -s /path/to/qore/modules/astparser/grammars/tree-sitter-qore/queries \
  ~/.config/helix/runtime/queries/qore
```

3. Fetch and build the grammar:

```bash
hx --grammar fetch
hx --grammar build
```

4. Verify with `hx --health qore` (should show green checks for `qls`, `highlights`, `indents`, `locals`, and `textobjects`).

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.

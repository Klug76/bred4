---
title: frontmatter probe
tags: [md, frontmatter]
---

# after frontmatter

Expected: the block above is YAML frontmatter, this heading is Markdown and the
fence below is JSON.

Known limitation (2026-11-13): the VM treats `\A` as line start, so the inner
frontmatter begin matches the closing `---` again and the whole file stays
YAML. This probe is the repro.

```json
{"a": 1}
```

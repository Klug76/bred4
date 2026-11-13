---
title: frontmatter probe
tags: [md, frontmatter]
---

# after frontmatter

Expected: the block above is YAML frontmatter, this heading is Markdown and the
fence below is JSON. The horizontal rule below must stay a separator and must
not open a second frontmatter block.

---

## after horizontal rule

```json
{"a": 1}
```

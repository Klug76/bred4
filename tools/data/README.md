# tools/data — generator inputs

External data read by table generators. It is not compiled and not shipped.

- `ucd/` — Unicode Character Database 18.0.0 files, `tools/gen_tables.py`
  and `tools/gen_fold_table.py` default to this directory. Keep the flat
  original names; the version is recorded in each file header and in the
  generated table banners.

  | File | UCD 18.0.0 source |
  |---|---|
  | `CaseFolding.txt` | `https://www.unicode.org/Public/18.0.0/ucd/CaseFolding.txt` |
  | `DerivedCoreProperties.txt` | `https://www.unicode.org/Public/18.0.0/ucd/DerivedCoreProperties.txt` |
  | `DerivedGeneralCategory.txt` | `https://www.unicode.org/Public/18.0.0/ucd/extracted/DerivedGeneralCategory.txt` |
  | `EastAsianWidth.txt` | `https://www.unicode.org/Public/18.0.0/ucd/EastAsianWidth.txt` |
  | `emoji-data.txt` | `https://www.unicode.org/Public/18.0.0/ucd/emoji/emoji-data.txt` |

  The files are Unicode, Inc. data (see each header for the license and
  `https://www.unicode.org/terms_of_use.html`).

# tools/data — generator inputs

External data read by table generators. It is not compiled and not shipped.

- `ucd/` — Unicode Character Database files (`CaseFolding.txt`,
  `DerivedCoreProperties.txt`, `DerivedGeneralCategory.txt`,
  `EastAsianWidth.txt`, `emoji-data.txt`). `tools/gen_tables.py` and
  `tools/gen_fold_table.py` default to this directory. Keep the original file
  names; the versions are recorded in the file headers.

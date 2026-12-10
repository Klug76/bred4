"""Single source for the extension -> encoding/BOM hint table.

Consumed by tools/gen_file_types.py, which writes the checked-in
src/core/brd_file_types.{c,h}. The encoding names mirror the BrdEncoding
enum in src/core/brd_file.h; BOM policy:
  "any"     -- no BOM convention for this type
  "unusual" -- a BOM is out of place for this type
"""

TYPES = [
    (".md",   "UTF8",  "unusual"),
    (".json", "UTF8",  "unusual"),
    (".yml",  "UTF8",  "unusual"),
    (".yaml", "UTF8",  "unusual"),
    (".ps1",  "UTF8",  "any"),
    (".psm1", "UTF8",  "any"),
    (".psd1", "UTF8",  "any"),
    (".reg",  "UTF8",  "any"),
    (".cmake", "UTF8", "any"),
    (".bat",  "CP866", "any"),
    (".cmd",  "CP866", "any"),
]

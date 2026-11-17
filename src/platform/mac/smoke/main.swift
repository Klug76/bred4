import Bred4Core
import AppKit

let pool = flo_pool_create(4, posix_vmem_ops())
assert(pool != nil)

let doc = brd_doc_new(pool)
assert(doc != nil)

let text = "hello"
var ei = BrdEditInfo()
var nr: Int32 = 0
var nc: Int32 = 0
for (i, c) in text.unicodeScalars.enumerated() {
    assert(brd_doc_insert_cp(doc, 0, Int32(i), c.value, &ei, &nr, &nc))
}

let lb = brd_doc_line_bytes(doc, 0)
let bytes = UnsafeBufferPointer(start: lb.ptr, count: Int(lb.len))
print("doc line 0:", String(decoding: bytes, as: UTF8.self))
assert(brd_doc_validate(doc, nil))
print("width U+4F60:", brd_width_cells(0x4F60))

brd_doc_close(doc)
flo_pool_destroy(pool)

_ = NSApplication.shared
print("smoke ok")

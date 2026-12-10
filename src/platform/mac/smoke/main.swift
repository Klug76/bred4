import Bred4Core
import AppKit

guard let pool = flo_pool_create(4, mac_vmem_ops()) else {
    print("smoke: pool create failed")
    exit(1)
}

guard let doc = brd_doc_new(pool) else {
    print("smoke: document create failed")
    exit(1)
}

let text = "hello"
var ei = BrdEditInfo()
var nr: Int32 = 0
var nc: Int32 = 0
for (i, c) in text.unicodeScalars.enumerated() {
    if !brd_doc_insert_cp(doc, 0, Int32(i), c.value, &ei, &nr, &nc) {
        print("smoke: insert failed")
        exit(1)
    }
}

let lb = brd_doc_line_bytes(doc, 0)
let bytes = UnsafeBufferPointer(start: lb.ptr, count: Int(lb.len))
print("doc line 0:", String(decoding: bytes, as: UTF8.self))
if !brd_doc_validate(doc, nil) {
    print("smoke: document validation failed")
    exit(1)
}
print("width U+4F60:", brd_width_cells(0x4F60))

brd_doc_close(doc)
flo_pool_destroy(pool)
print("smoke ok")

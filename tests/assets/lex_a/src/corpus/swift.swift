// Swift sample
/* Block comment
   with a second line. */

import Foundation

@MainActor
struct Greeter {
    let name: String
    var count: Int = 0
    private(set) var tags: [String] = ["swift", "mac"]

    func greet(_ other: String) -> String {
        let message = "Hello, \(other)! Count: \(count)"
        return message
    }
}

enum Direction: String, CaseIterable {
    case north = "N"
    case south = "S"
}

protocol Named {
    var name: String { get }
}

extension Greeter: Named {
    func bump() {
        count += 1
    }
}

func parse(_ text: String) throws -> Int {
    guard let value = Int(text) else {
        throw NSError(domain: "sample", code: 1)
    }
    if value > 10 {
        return value
    } else {
        return 0
    }
}

let numbers: [Int] = [1, 2, 3, 42, 0xFF]
let table: [String: Double] = ["pi": 3.14, "e": 2.71]
let optional: String? = nil
let multiline = """
line one
line two \(numbers.count)
"""
let doubled = numbers.map { $0 * 2 }
let total = doubled.reduce(0, +)

switch total {
case 0:
    print("empty")
case 1...10:
    print("small")
default:
    print("large")
}

do {
    let n = try parse("123")
    print(n)
} catch {
    print(error)
}

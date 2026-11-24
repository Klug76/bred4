import Foundation

// Swift sample for manual review
struct Point: Equatable {
    var x: Double
    var y: Double

    func distance(to other: Point) -> Double {
        let dx = x - other.x
        let dy = y - other.y
        return (dx * dx + dy * dy).squareRoot()
    }
}

@MainActor
final class Store {
    private(set) var points: [Point] = []

    func add(_ point: Point) {
        points.append(point)
    }
}

let origin = Point(x: 0, y: 0)
let unit = Point(x: 3, y: 4)
print(origin.distance(to: unit))

let text = """
A multiline string
with \(unit.x) and \(unit.y)
"""

enum Mode { case fast, safe }
let mode: Mode = .safe
switch mode {
case .fast: print("fast")
case .safe: print("safe")
}

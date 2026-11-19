import Foundation

/* Wall-clock asserts run only in the perf CTest entry, which sets
 * BRED4_STRICT_TIMING=1; the blocking gate prints and ignores them,
 * mirroring tests/test_timing.h on the Win32 side. */
enum MacPerf {
    static func strict() -> Bool {
        guard let value = ProcessInfo.processInfo.environment["BRED4_STRICT_TIMING"],
              !value.isEmpty, value != "0" else {
            return false
        }
        return true
    }

    static func measure<T>(_ body: () -> T) -> (result: T, ms: Double) {
        let start = DispatchTime.now().uptimeNanoseconds
        let result = body()
        let ms = Double(DispatchTime.now().uptimeNanoseconds - start) / 1_000_000
        return (result, ms)
    }

    static func median(_ values: [Double]) -> Double {
        guard !values.isEmpty else { return .infinity }
        return values.sorted()[values.count / 2]
    }

    @discardableResult
    static func check(_ name: String, _ ms: Double, under budget: Double) -> Bool {
        print(String(format: "perf %@: %.2f ms (budget %.0f)", name, ms, budget))
        if ms < budget { return true }
        if strict() {
            MacTest.expect(false, "\(name) within \(budget) ms")
        } else {
            print(String(format: "timing (non-strict) missed: %@ %.2f ms",
                         name, ms))
        }
        return false
    }
}

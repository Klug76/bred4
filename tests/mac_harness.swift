import Foundation

/* Minimal Swift test harness: ctest only checks the exit code and the
 * failure output, mirroring the utest binaries' contract. */
enum MacTest {
    static var failures: [String] = []

    static func expect(_ cond: Bool, _ name: String) {
        if cond {
            print("ok \(name)")
        } else {
            print("FAIL \(name)")
            failures.append(name)
        }
    }

    static func expectEq<T: Equatable>(_ got: T, _ want: T, _ name: String) {
        expect(got == want, "\(name) (got \(got), want \(want))")
    }

    static func finish() -> Never {
        if failures.isEmpty {
            print("all ok")
            exit(0)
        }
        print("\(failures.count) failed")
        exit(1)
    }
}

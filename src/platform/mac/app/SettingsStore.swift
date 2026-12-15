import Bred4Core
import Darwin
import Foundation

/* View preferences that survive a restart. The core owns the INI text
 * form; this store owns the Application Support path, the file access and
 * the value clamping (see check_fs_policy_mac.cmake for the FS policy). */
struct MacSettings: Equatable {
    var lineNumbers = true
    var invisibles = false
    var crosshair = false
    var highlightBrackets = true
    var wrap = false
    var fontPt: Int32 = 13
    var theme: Int32 = 0     /* 0 system, 1 light, 2 dark */
    var vspaceOverrides: [String: Bool] = [:]
    var syntaxEnabled = true
    var diagnosticsEnabled = true
    var diagTips = true
    var printSyntaxColors = false
    var printPageNumbers = true
    var printMarginXmm: Int32 = PrintMargins.standard.xMM
    var printMarginYmm: Int32 = PrintMargins.standard.yMM
    /* Extension -> BrdLang raw value; 0 disables, absent means auto. */
    var syntaxOverrides: [String: Int32] = [:]
    /* Extension -> 0 default, 1 on, 2 off. */
    var diagOverrides: [String: Int32] = [:]
}

/* Fields this instance changed since its last successful save. A nil
 * scalar and empty dictionaries mean "not touched", so a save can merge
 * only our changes into a file another instance may have rewritten. */
private struct SettingsPatch {
    var lineNumbers: Bool?
    var invisibles: Bool?
    var crosshair: Bool?
    var highlightBrackets: Bool?
    var wrap: Bool?
    var fontPt: Int32?
    var theme: Int32?
    var syntaxEnabled: Bool?
    var diagnosticsEnabled: Bool?
    var diagTips: Bool?
    var printSyntaxColors: Bool?
    var printPageNumbers: Bool?
    var printMarginXmm: Int32?
    var printMarginYmm: Int32?
    var vspaceSet: [String: Bool] = [:]
    var vspaceRemove: Set<String> = []
    var syntaxSet: [String: Int32] = [:]
    var syntaxRemove: Set<String> = []
    var diagSet: [String: Int32] = [:]
    var diagRemove: Set<String> = []

    init() {}

    init(from old: MacSettings, to new: MacSettings) {
        if old.lineNumbers != new.lineNumbers { lineNumbers = new.lineNumbers }
        if old.invisibles != new.invisibles { invisibles = new.invisibles }
        if old.crosshair != new.crosshair { crosshair = new.crosshair }
        if old.highlightBrackets != new.highlightBrackets {
            highlightBrackets = new.highlightBrackets
        }
        if old.wrap != new.wrap { wrap = new.wrap }
        if old.fontPt != new.fontPt { fontPt = new.fontPt }
        if old.theme != new.theme { theme = new.theme }
        if old.syntaxEnabled != new.syntaxEnabled {
            syntaxEnabled = new.syntaxEnabled
        }
        if old.diagnosticsEnabled != new.diagnosticsEnabled {
            diagnosticsEnabled = new.diagnosticsEnabled
        }
        if old.diagTips != new.diagTips { diagTips = new.diagTips }
        if old.printSyntaxColors != new.printSyntaxColors {
            printSyntaxColors = new.printSyntaxColors
        }
        if old.printPageNumbers != new.printPageNumbers {
            printPageNumbers = new.printPageNumbers
        }
        if old.printMarginXmm != new.printMarginXmm {
            printMarginXmm = new.printMarginXmm
        }
        if old.printMarginYmm != new.printMarginYmm {
            printMarginYmm = new.printMarginYmm
        }
        for (key, value) in new.vspaceOverrides
            where old.vspaceOverrides[key] != value {
            vspaceSet[key] = value
        }
        for key in old.vspaceOverrides.keys
            where new.vspaceOverrides[key] == nil {
            vspaceRemove.insert(key)
        }
        for (key, value) in new.syntaxOverrides
            where old.syntaxOverrides[key] != value {
            syntaxSet[key] = value
        }
        for key in old.syntaxOverrides.keys
            where new.syntaxOverrides[key] == nil {
            syntaxRemove.insert(key)
        }
        for (key, value) in new.diagOverrides
            where old.diagOverrides[key] != value {
            diagSet[key] = value
        }
        for key in old.diagOverrides.keys
            where new.diagOverrides[key] == nil {
            diagRemove.insert(key)
        }
    }

    var isEmpty: Bool {
        lineNumbers == nil && invisibles == nil && crosshair == nil
            && highlightBrackets == nil && wrap == nil && fontPt == nil
            && theme == nil && syntaxEnabled == nil
            && diagnosticsEnabled == nil && diagTips == nil
            && printSyntaxColors == nil && printPageNumbers == nil
            && printMarginXmm == nil && printMarginYmm == nil
            && vspaceSet.isEmpty && vspaceRemove.isEmpty
            && syntaxSet.isEmpty && syntaxRemove.isEmpty
            && diagSet.isEmpty && diagRemove.isEmpty
    }

    mutating func merge(_ newer: SettingsPatch) {
        if let value = newer.lineNumbers { lineNumbers = value }
        if let value = newer.invisibles { invisibles = value }
        if let value = newer.crosshair { crosshair = value }
        if let value = newer.highlightBrackets { highlightBrackets = value }
        if let value = newer.wrap { wrap = value }
        if let value = newer.fontPt { fontPt = value }
        if let value = newer.theme { theme = value }
        if let value = newer.syntaxEnabled { syntaxEnabled = value }
        if let value = newer.diagnosticsEnabled {
            diagnosticsEnabled = value
        }
        if let value = newer.diagTips { diagTips = value }
        if let value = newer.printSyntaxColors { printSyntaxColors = value }
        if let value = newer.printPageNumbers { printPageNumbers = value }
        if let value = newer.printMarginXmm { printMarginXmm = value }
        if let value = newer.printMarginYmm { printMarginYmm = value }
        for (key, value) in newer.vspaceSet {
            vspaceRemove.remove(key)
            vspaceSet[key] = value
        }
        for key in newer.vspaceRemove {
            vspaceSet.removeValue(forKey: key)
            vspaceRemove.insert(key)
        }
        for (key, value) in newer.syntaxSet {
            syntaxRemove.remove(key)
            syntaxSet[key] = value
        }
        for key in newer.syntaxRemove {
            syntaxSet.removeValue(forKey: key)
            syntaxRemove.insert(key)
        }
        for (key, value) in newer.diagSet {
            diagRemove.remove(key)
            diagSet[key] = value
        }
        for key in newer.diagRemove {
            diagSet.removeValue(forKey: key)
            diagRemove.insert(key)
        }
    }

    func apply(to settings: inout MacSettings) {
        if let value = lineNumbers { settings.lineNumbers = value }
        if let value = invisibles { settings.invisibles = value }
        if let value = crosshair { settings.crosshair = value }
        if let value = highlightBrackets { settings.highlightBrackets = value }
        if let value = wrap { settings.wrap = value }
        if let value = fontPt { settings.fontPt = value }
        if let value = theme { settings.theme = value }
        if let value = syntaxEnabled { settings.syntaxEnabled = value }
        if let value = diagnosticsEnabled {
            settings.diagnosticsEnabled = value
        }
        if let value = diagTips { settings.diagTips = value }
        if let value = printSyntaxColors { settings.printSyntaxColors = value }
        if let value = printPageNumbers { settings.printPageNumbers = value }
        if let value = printMarginXmm { settings.printMarginXmm = value }
        if let value = printMarginYmm { settings.printMarginYmm = value }
        for (key, value) in vspaceSet {
            settings.vspaceOverrides[key] = value
        }
        for key in vspaceRemove {
            settings.vspaceOverrides.removeValue(forKey: key)
        }
        for (key, value) in syntaxSet {
            settings.syntaxOverrides[key] = value
        }
        for key in syntaxRemove {
            settings.syntaxOverrides.removeValue(forKey: key)
        }
        for (key, value) in diagSet {
            settings.diagOverrides[key] = value
        }
        for key in diagRemove {
            settings.diagOverrides.removeValue(forKey: key)
        }
    }
}

final class SettingsStore {
    private(set) var values = MacSettings()
    private let fileURL: URL
    private let lockURL: URL
    private var pending = SettingsPatch()

    init?(fileURL: URL? = nil) {
        if let fileURL = fileURL {
            self.fileURL = fileURL
        } else {
            guard let base = FileManager.default.urls(for: .applicationSupportDirectory,
                                                      in: .userDomainMask).first
            else { return nil }
            self.fileURL = base
                .appendingPathComponent("Bred4", isDirectory: true)
                .appendingPathComponent("settings.ini")
        }
        lockURL = self.fileURL.appendingPathExtension("lock")
        values = Self.readSettings(from: self.fileURL) ?? MacSettings()
    }

    func update(_ mutate: (inout MacSettings) -> Void) {
        let before = values
        mutate(&values)
        Self.clamp(&values)
        let patch = SettingsPatch(from: before, to: values)
        guard !patch.isEmpty else {
            if !pending.isEmpty { save(SettingsPatch()) }
            return
        }
        save(patch)
    }

    private static func extKey(forPath path: String?) -> String {
        guard let path = path, !path.isEmpty else { return "untitled" }
        let ext = (path as NSString).pathExtension.lowercased()
        return safeExtension(ext) ?? "untitled"
    }

    /* An extension becomes part of an INI key line: a control character or
     * '=' would split the line or the key, so those fold to '_'. */
    private static func safeExtension(_ ext: String) -> String? {
        guard !ext.isEmpty else { return nil }
        var out = String.UnicodeScalarView()
        for scalar in ext.unicodeScalars {
            if scalar.value == 0x3D || scalar.value < 0x20
                || scalar.value == 0x7F {
                out.append("_")
            } else {
                out.append(scalar)
            }
        }
        return String(out)
    }

    /* A key read back from the file is used as stored; malformed suffixes
     * are dropped instead of being reinterpreted. */
    private static func storedExtension(_ ext: String) -> String? {
        guard !ext.isEmpty else { return nil }
        for scalar in ext.unicodeScalars
            where scalar.value == 0x3D || scalar.value < 0x20
                || scalar.value == 0x7F {
            return nil
        }
        return ext
    }

    /* Plain text (and an untitled buffer) keeps virtual space off; other
     * languages turn it on, matching brd_indent_defaults. */
    private static func defaultVspace(forPath path: String?) -> Bool {
        let lang: BrdLang
        if let path = path, !path.isEmpty {
            lang = path.withCString { brd_lang_from_path($0) }
        } else {
            lang = BRD_LANG_NONE
        }
        return brd_indent_defaults(lang).vspace
    }

    func vspace(forPath path: String?) -> Bool {
        let key = Self.extKey(forPath: path)
        if let value = values.vspaceOverrides[key] { return value }
        return Self.defaultVspace(forPath: path)
    }

    func setVspace(_ on: Bool, forPath path: String?) {
        let key = Self.extKey(forPath: path)
        update { $0.vspaceOverrides[key] = on }
    }

    static func extensionKey(forPath path: String?) -> String {
        extKey(forPath: path)
    }

    func syntaxValue(forPath path: String?) -> Int32? {
        syntaxValue(forExtension: Self.extKey(forPath: path))
    }

    func syntaxValue(forExtension ext: String) -> Int32? {
        values.syntaxOverrides[ext]
    }

    func setSyntax(_ value: Int32?, forPath path: String?) {
        setSyntax(value, forExtension: Self.extKey(forPath: path))
    }

    func setSyntax(_ value: Int32?, forExtension ext: String) {
        update {
            if let value = value {
                $0.syntaxOverrides[ext] = value
            } else {
                $0.syntaxOverrides.removeValue(forKey: ext)
            }
        }
    }

    func diagValue(forPath path: String?) -> Int32 {
        diagValue(forExtension: Self.extKey(forPath: path))
    }

    func diagValue(forExtension ext: String) -> Int32 {
        values.diagOverrides[ext] ?? 0
    }

    func setDiag(_ value: Int32, forPath path: String?) {
        setDiag(value, forExtension: Self.extKey(forPath: path))
    }

    func setDiag(_ value: Int32, forExtension ext: String) {
        update {
            if value == 0 {
                $0.diagOverrides.removeValue(forKey: ext)
            } else {
                $0.diagOverrides[ext] = value
            }
        }
    }

    private static func clamp(_ settings: inout MacSettings) {
        settings.fontPt = min(max(settings.fontPt, 6), 72)
        settings.theme = min(max(settings.theme, 0), 2)
        settings.printMarginXmm = PrintMargins.clamp(settings.printMarginXmm)
        settings.printMarginYmm = PrintMargins.clamp(settings.printMarginYmm)
        let langMax = Int32(BRD_LANG_COUNT.rawValue)
        settings.vspaceOverrides = settings.vspaceOverrides.filter {
            Self.storedExtension($0.key) != nil
        }
        settings.syntaxOverrides = settings.syntaxOverrides.filter {
            Self.storedExtension($0.key) != nil
                && $0.value >= 0 && $0.value < langMax
        }
        settings.diagOverrides = settings.diagOverrides.filter {
            Self.storedExtension($0.key) != nil
                && $0.value >= 0 && $0.value <= 2
        }
    }

    private static func readSettings(from url: URL) -> MacSettings? {
        guard let data = try? Data(contentsOf: url), !data.isEmpty,
              let base = data.withUnsafeBytes({ $0.baseAddress }) else { return nil }
        var settings = MacSettings()
        var reader = BrdIniReader()
        guard brd_ini_r_init(&reader, base.assumingMemoryBound(to: CChar.self),
                             data.count, 1) else { return nil }
        var line = BrdIniLine()
        while brd_ini_r_next(&reader, &line) {
            guard let key = line.key else { continue }
            let name = String(
                decoding: UnsafeRawBufferPointer(start: key, count: line.key_len),
                as: UTF8.self)
            var value: Int32 = 0
            guard brd_ini_parse_i32(line.value, line.value_len, &value) else {
                continue
            }
            if name.hasPrefix("vspace.") {
                if let ext = Self.storedExtension(String(name.dropFirst(7))) {
                    settings.vspaceOverrides[ext] = value != 0
                }
                continue
            }
            if name.hasPrefix("syntax.") {
                if let ext = Self.storedExtension(String(name.dropFirst(7))) {
                    settings.syntaxOverrides[ext] = value
                }
                continue
            }
            if name.hasPrefix("diag.") {
                if let ext = Self.storedExtension(String(name.dropFirst(5))) {
                    settings.diagOverrides[ext] = value
                }
                continue
            }
            switch name {
            case "line_numbers": settings.lineNumbers = value != 0
            case "invisibles": settings.invisibles = value != 0
            case "crosshair": settings.crosshair = value != 0
            case "highlight_brackets": settings.highlightBrackets = value != 0
            case "wrap": settings.wrap = value != 0
            case "font_pt": settings.fontPt = value
            case "theme": settings.theme = value
            case "syntax": settings.syntaxEnabled = value != 0
            case "diagnostics": settings.diagnosticsEnabled = value != 0
            case "diag_tips": settings.diagTips = value != 0
            case "print_syntax_colors": settings.printSyntaxColors = value != 0
            case "print_page_numbers": settings.printPageNumbers = value != 0
            case "print_margin_x_mm":
                if value >= 0 && value <= PrintMargins.maxMM {
                    settings.printMarginXmm = value
                }
            case "print_margin_y_mm":
                if value >= 0 && value <= PrintMargins.maxMM {
                    settings.printMarginYmm = value
                }
            default: break
            }
        }
        clamp(&settings)
        return settings
    }

    private static func write(_ settings: MacSettings, to url: URL) -> Bool {
        var writer = BrdIniWriter()
        brd_ini_w_init(&writer)
        brd_ini_w_header(&writer, 1)
        brd_ini_w_section(&writer, "view")
        brd_ini_w_key_i32(&writer, "line_numbers", settings.lineNumbers ? 1 : 0)
        brd_ini_w_key_i32(&writer, "invisibles", settings.invisibles ? 1 : 0)
        brd_ini_w_key_i32(&writer, "crosshair", settings.crosshair ? 1 : 0)
        brd_ini_w_key_i32(&writer, "highlight_brackets",
                          settings.highlightBrackets ? 1 : 0)
        brd_ini_w_key_i32(&writer, "wrap", settings.wrap ? 1 : 0)
        brd_ini_w_key_i32(&writer, "font_pt", settings.fontPt)
        brd_ini_w_key_i32(&writer, "theme", settings.theme)
        if !settings.vspaceOverrides.isEmpty {
            brd_ini_w_section(&writer, "indent")
            for (ext, on) in settings.vspaceOverrides.sorted(by: { $0.key < $1.key })
                where Self.storedExtension(ext) != nil {
                ("vspace." + ext).withCString {
                    brd_ini_w_key_i32(&writer, $0, on ? 1 : 0)
                }
            }
        }
        brd_ini_w_section(&writer, "syntax")
        brd_ini_w_key_i32(&writer, "syntax", settings.syntaxEnabled ? 1 : 0)
        brd_ini_w_key_i32(&writer, "diagnostics",
                         settings.diagnosticsEnabled ? 1 : 0)
        brd_ini_w_key_i32(&writer, "diag_tips", settings.diagTips ? 1 : 0)
        for (ext, lang) in settings.syntaxOverrides.sorted(by: { $0.key < $1.key })
            where Self.storedExtension(ext) != nil {
            ("syntax." + ext).withCString {
                brd_ini_w_key_i32(&writer, $0, lang)
            }
        }
        for (ext, mode) in settings.diagOverrides.sorted(by: { $0.key < $1.key })
            where Self.storedExtension(ext) != nil {
            ("diag." + ext).withCString {
                brd_ini_w_key_i32(&writer, $0, mode)
            }
        }
        brd_ini_w_section(&writer, "print")
        brd_ini_w_key_i32(&writer, "print_syntax_colors",
                          settings.printSyntaxColors ? 1 : 0)
        brd_ini_w_key_i32(&writer, "print_page_numbers",
                          settings.printPageNumbers ? 1 : 0)
        brd_ini_w_key_i32(&writer, "print_margin_x_mm",
                          settings.printMarginXmm)
        brd_ini_w_key_i32(&writer, "print_margin_y_mm",
                          settings.printMarginYmm)
        var len = 0
        guard let raw = brd_ini_w_finish(&writer, &len) else {
            brd_ini_w_free(&writer)
            return false
        }
        let data = Data(bytes: raw, count: len)
        free(raw)
        do {
            try FileManager.default.createDirectory(
                at: url.deletingLastPathComponent(),
                withIntermediateDirectories: true)
            try data.write(to: url, options: .atomic)
            return true
        } catch {
            return false
        }
    }

    /* Merge only this instance's changed fields into the file under the
     * shared lock, so two app instances changing different settings do not
     * overwrite each other. A failed lock/write keeps the patch pending for
     * the next successful save; memory already reflects the change. */
    private func save(_ patch: SettingsPatch) {
        var all = pending
        all.merge(patch)
        let result = withStateLock { () -> Bool in
            var disk = Self.readSettings(from: fileURL) ?? MacSettings()
            all.apply(to: &disk)
            Self.clamp(&disk)
            guard Self.write(disk, to: fileURL) else { return false }
            values = disk
            return true
        }
        if let ok = result, ok {
            pending = SettingsPatch()
        } else {
            pending = all
            MacLog.event(result == nil
                         ? "settings: lock unavailable, memory only"
                         : "settings: save failed")
        }
    }

    private func withStateLock<T>(_ body: () -> T?) -> T? {
        try? FileManager.default.createDirectory(
            at: fileURL.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        let fd = open(lockURL.path, O_CREAT | O_RDWR, 0o600)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        guard acquire(fd) else { return nil }
        defer { flock(fd, LOCK_UN) }
        return body()
    }

    private func acquire(_ fd: Int32) -> Bool {
        let deadline = DispatchTime.now().uptimeNanoseconds + 250_000_000
        while true {
            if flock(fd, LOCK_EX | LOCK_NB) == 0 { return true }
            if errno != EWOULDBLOCK && errno != EAGAIN { return false }
            if DispatchTime.now().uptimeNanoseconds >= deadline { return false }
            usleep(10_000)
        }
    }
}

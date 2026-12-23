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
    /* Extension -> tab stop width (1...16); absent means the default. */
    var tabSizeOverrides: [String: Int32] = [:]
    /* Extension -> 1 spaces, 2 tabs; absent means Auto. */
    var indentOverrides: [String: Int32] = [:]
    /* 0 notify, 1 ask, 2 auto (Win32 reload_on_activate). */
    var reloadMode: Int32 = 2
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
    var tabSizeSet: [String: Int32] = [:]
    var tabSizeRemove: Set<String> = []
    var indentSet: [String: Int32] = [:]
    var indentRemove: Set<String> = []
    var reloadMode: Int32?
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
        if old.reloadMode != new.reloadMode { reloadMode = new.reloadMode }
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
        for (key, value) in new.tabSizeOverrides
            where old.tabSizeOverrides[key] != value {
            tabSizeSet[key] = value
        }
        for key in old.tabSizeOverrides.keys
            where new.tabSizeOverrides[key] == nil {
            tabSizeRemove.insert(key)
        }
        for (key, value) in new.indentOverrides
            where old.indentOverrides[key] != value {
            indentSet[key] = value
        }
        for key in old.indentOverrides.keys
            where new.indentOverrides[key] == nil {
            indentRemove.insert(key)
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
            && reloadMode == nil
            && vspaceSet.isEmpty && vspaceRemove.isEmpty
            && tabSizeSet.isEmpty && tabSizeRemove.isEmpty
            && indentSet.isEmpty && indentRemove.isEmpty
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
        if let value = newer.reloadMode { reloadMode = value }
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
        for (key, value) in newer.tabSizeSet {
            tabSizeRemove.remove(key)
            tabSizeSet[key] = value
        }
        for key in newer.tabSizeRemove {
            tabSizeSet.removeValue(forKey: key)
            tabSizeRemove.insert(key)
        }
        for (key, value) in newer.indentSet {
            indentRemove.remove(key)
            indentSet[key] = value
        }
        for key in newer.indentRemove {
            indentSet.removeValue(forKey: key)
            indentRemove.insert(key)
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
        if let value = reloadMode { settings.reloadMode = value }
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
        for (key, value) in tabSizeSet {
            settings.tabSizeOverrides[key] = value
        }
        for key in tabSizeRemove {
            settings.tabSizeOverrides.removeValue(forKey: key)
        }
        for (key, value) in indentSet {
            settings.indentOverrides[key] = value
        }
        for key in indentRemove {
            settings.indentOverrides.removeValue(forKey: key)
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

    /* An extension becomes part of an INI key line: a path separator,
     * '=' or control character would split the line or the key, so those
     * fold to '_'. */
    private static func safeExtension(_ ext: String) -> String? {
        guard !ext.isEmpty else { return nil }
        var out = String.UnicodeScalarView()
        for scalar in ext.unicodeScalars {
            if scalar.value == 0x3D || scalar.value == 0x2F
                || scalar.value == 0x5C || scalar.value < 0x20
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
            where scalar.value == 0x3D || scalar.value == 0x2F
                || scalar.value == 0x5C || scalar.value < 0x20
                || scalar.value == 0x7F {
            return nil
        }
        return ext
    }

    private static func normalizedExtension(_ ext: String) -> String {
        let lower = ext.trimmingCharacters(in: .whitespaces).lowercased()
        return safeExtension(lower) ?? "untitled"
    }

    static func languageForPath(_ path: String?) -> BrdLang {
        guard let path = path, !path.isEmpty else { return BRD_LANG_NONE }
        return path.withCString { brd_lang_from_path($0) }
    }

    static func languageForExtension(_ ext: String) -> BrdLang {
        let key = normalizedExtension(ext)
        if key == "untitled" { return BRD_LANG_NONE }
        return ("x." + key).withCString { brd_lang_from_path($0) }
    }

    static func defaultIndent(forLanguage lang: BrdLang) -> BrdIndentPrefs {
        brd_indent_defaults(lang)
    }

    static func defaultIndent(forPath path: String?) -> BrdIndentPrefs {
        brd_indent_defaults(languageForPath(path))
    }

    static func clampTabSize(_ size: Int32) -> Int32 {
        min(max(size, 1), 16)
    }

    static func parseTabSize(_ text: String) -> Int32? {
        let trimmed = text.trimmingCharacters(in: .whitespaces)
        guard let value = Int(trimmed) else { return nil }
        return clampTabSize(Int32(clamping: value))
    }

    private func resolveIndent(key: String, language: BrdLang) -> BrdIndentPrefs {
        var prefs = brd_indent_defaults(language)
        if let size = values.tabSizeOverrides[key] {
            prefs.tab_size = size
        }
        if let raw = values.indentOverrides[key], raw >= 0, raw <= 2 {
            prefs.mode = BrdIndentMode(UInt32(raw))
        }
        if let on = values.vspaceOverrides[key] { prefs.vspace = on }
        return prefs
    }

    func indent(forPath path: String?, language: BrdLang? = nil) -> BrdIndentPrefs {
        let key = Self.extKey(forPath: path)
        let lang = language ?? Self.languageForPath(path)
        return resolveIndent(key: key, language: lang)
    }

    func indent(forExtension ext: String,
                language: BrdLang? = nil) -> BrdIndentPrefs {
        let key = Self.normalizedExtension(ext)
        let lang = language ?? Self.languageForExtension(key)
        return resolveIndent(key: key, language: lang)
    }

    func tabSize(forPath path: String?, language: BrdLang? = nil) -> Int32 {
        indent(forPath: path, language: language).tab_size
    }

    func indentMode(forPath path: String?,
                    language: BrdLang? = nil) -> BrdIndentMode {
        indent(forPath: path, language: language).mode
    }

    func vspace(forPath path: String?, language: BrdLang? = nil) -> Bool {
        indent(forPath: path, language: language).vspace
    }

    func vspace(forExtension ext: String, language: BrdLang? = nil) -> Bool {
        indent(forExtension: ext, language: language).vspace
    }

    private func applyTabSize(_ size: Int32, key: String, defaultSize: Int32) {
        let clamped = Self.clampTabSize(size)
        update {
            if clamped == defaultSize {
                $0.tabSizeOverrides.removeValue(forKey: key)
            } else {
                $0.tabSizeOverrides[key] = clamped
            }
        }
    }

    func setTabSize(_ size: Int32, forPath path: String?,
                    language: BrdLang? = nil) {
        let key = Self.extKey(forPath: path)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForPath(path))
        applyTabSize(size, key: key, defaultSize: def.tab_size)
    }

    func setTabSize(_ size: Int32, forExtension ext: String,
                    language: BrdLang? = nil) {
        let key = Self.normalizedExtension(ext)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForExtension(key))
        applyTabSize(size, key: key, defaultSize: def.tab_size)
    }

    private static func indentModeValue(_ mode: BrdIndentMode) -> Int32 {
        if mode == BRD_INDENT_SPACES { return 1 }
        if mode == BRD_INDENT_TABS { return 2 }
        return 0
    }

    private func applyIndentMode(_ mode: BrdIndentMode, key: String,
                                 defaultMode: BrdIndentMode) {
        let raw = Self.indentModeValue(mode)
        update {
            if raw == 0 || mode == defaultMode {
                $0.indentOverrides.removeValue(forKey: key)
            } else {
                $0.indentOverrides[key] = raw
            }
        }
    }

    func setIndentMode(_ mode: BrdIndentMode, forPath path: String?,
                       language: BrdLang? = nil) {
        let key = Self.extKey(forPath: path)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForPath(path))
        applyIndentMode(mode, key: key, defaultMode: def.mode)
    }

    func setIndentMode(_ mode: BrdIndentMode, forExtension ext: String,
                       language: BrdLang? = nil) {
        let key = Self.normalizedExtension(ext)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForExtension(key))
        applyIndentMode(mode, key: key, defaultMode: def.mode)
    }

    private func applyVspace(_ on: Bool, key: String, defaultOn: Bool) {
        update {
            if on == defaultOn {
                $0.vspaceOverrides.removeValue(forKey: key)
            } else {
                $0.vspaceOverrides[key] = on
            }
        }
    }

    func setVspace(_ on: Bool, forPath path: String?,
                   language: BrdLang? = nil) {
        let key = Self.extKey(forPath: path)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForPath(path))
        applyVspace(on, key: key, defaultOn: def.vspace)
    }

    func setVspace(_ on: Bool, forExtension ext: String,
                   language: BrdLang? = nil) {
        let key = Self.normalizedExtension(ext)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForExtension(key))
        applyVspace(on, key: key, defaultOn: def.vspace)
    }

    func setIndent(tabSize: Int32, mode: BrdIndentMode, vspace: Bool,
                   forExtension ext: String, language: BrdLang? = nil) {
        let key = Self.normalizedExtension(ext)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForExtension(key))
        let size = Self.clampTabSize(tabSize)
        let raw = Self.indentModeValue(mode)
        update { s in
            if size == def.tab_size {
                s.tabSizeOverrides.removeValue(forKey: key)
            } else {
                s.tabSizeOverrides[key] = size
            }
            if raw == 0 || mode == def.mode {
                s.indentOverrides.removeValue(forKey: key)
            } else {
                s.indentOverrides[key] = raw
            }
            if vspace == def.vspace {
                s.vspaceOverrides.removeValue(forKey: key)
            } else {
                s.vspaceOverrides[key] = vspace
            }
        }
    }

    func setTypeOverrides(forExtension ext: String, language: BrdLang?,
                          syntax: Int32?, diag: Int32,
                          tabSize: Int32, mode: BrdIndentMode,
                          vspace: Bool) {
        let key = Self.normalizedExtension(ext)
        let def = Self.defaultIndent(forLanguage:
                                        language ?? Self.languageForExtension(key))
        let size = Self.clampTabSize(tabSize)
        let raw = Self.indentModeValue(mode)
        update { s in
            if let syntax = syntax {
                s.syntaxOverrides[key] = syntax
            } else {
                s.syntaxOverrides.removeValue(forKey: key)
            }
            if diag == 0 {
                s.diagOverrides.removeValue(forKey: key)
            } else {
                s.diagOverrides[key] = diag
            }
            if size == def.tab_size {
                s.tabSizeOverrides.removeValue(forKey: key)
            } else {
                s.tabSizeOverrides[key] = size
            }
            if raw == 0 || mode == def.mode {
                s.indentOverrides.removeValue(forKey: key)
            } else {
                s.indentOverrides[key] = raw
            }
            if vspace == def.vspace {
                s.vspaceOverrides.removeValue(forKey: key)
            } else {
                s.vspaceOverrides[key] = vspace
            }
        }
    }

    func clearTypeOverrides(forExtension ext: String) {
        let key = Self.normalizedExtension(ext)
        update { s in
            s.syntaxOverrides.removeValue(forKey: key)
            s.diagOverrides.removeValue(forKey: key)
            s.tabSizeOverrides.removeValue(forKey: key)
            s.indentOverrides.removeValue(forKey: key)
            s.vspaceOverrides.removeValue(forKey: key)
        }
    }

    var reloadMode: MacReloadMode { MacReloadMode(setting: values.reloadMode) }

    func setReloadMode(_ mode: MacReloadMode) {
        update { $0.reloadMode = mode.settingValue }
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
        settings.reloadMode = min(max(settings.reloadMode, 0), 2)
        settings.printMarginXmm = PrintMargins.clamp(settings.printMarginXmm)
        settings.printMarginYmm = PrintMargins.clamp(settings.printMarginYmm)
        let langMax = Int32(BRD_LANG_COUNT.rawValue)
        settings.vspaceOverrides = settings.vspaceOverrides.filter {
            Self.storedExtension($0.key) != nil
        }
        settings.tabSizeOverrides = settings.tabSizeOverrides.filter {
            Self.storedExtension($0.key) != nil
                && $0.value >= 1 && $0.value <= 16
        }
        settings.indentOverrides = settings.indentOverrides.filter {
            Self.storedExtension($0.key) != nil
                && $0.value >= 1 && $0.value <= 2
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
            if name.hasPrefix("indent.") {
                guard let ext = Self.storedExtension(String(name.dropFirst(7)))
                else { continue }
                let text = line.value.map {
                    String(decoding: UnsafeRawBufferPointer(start: $0,
                                                             count: line.value_len),
                           as: UTF8.self)
                } ?? ""
                switch text {
                case "spaces": settings.indentOverrides[ext] = 1
                case "tabs": settings.indentOverrides[ext] = 2
                case "auto": settings.indentOverrides.removeValue(forKey: ext)
                default: break
                }
                continue
            }
            if name.hasPrefix("vspace.") {
                guard let ext = Self.storedExtension(String(name.dropFirst(7)))
                else { continue }
                var value: Int32 = 0
                if brd_ini_parse_i32(line.value, line.value_len, &value) {
                    if value == 0 || value == 1 {
                        settings.vspaceOverrides[ext] = value != 0
                    }
                } else if let ptr = line.value {
                    let text = String(
                        decoding: UnsafeRawBufferPointer(start: ptr,
                                                         count: line.value_len),
                        as: UTF8.self)
                    if text == "on" { settings.vspaceOverrides[ext] = true }
                    else if text == "off" { settings.vspaceOverrides[ext] = false }
                }
                continue
            }
            if name.hasPrefix("tab.") {
                guard let ext = Self.storedExtension(String(name.dropFirst(4)))
                else { continue }
                var value: Int32 = 0
                if brd_ini_parse_i32(line.value, line.value_len, &value),
                   value >= 1, value <= 16 {
                    settings.tabSizeOverrides[ext] = value
                }
                continue
            }
            var value: Int32 = 0
            guard brd_ini_parse_i32(line.value, line.value_len, &value) else {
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
            case "reload_on_activate":
                if value >= 0 && value <= 2 { settings.reloadMode = value }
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
        let indentKeys = Set(settings.tabSizeOverrides.keys)
            .union(settings.indentOverrides.keys)
            .union(settings.vspaceOverrides.keys)
            .filter { Self.storedExtension($0) != nil }
            .sorted()
        if !indentKeys.isEmpty {
            brd_ini_w_section(&writer, "indent")
            for ext in indentKeys {
                if let size = settings.tabSizeOverrides[ext] {
                    ("tab." + ext).withCString {
                        brd_ini_w_key_i32(&writer, $0, size)
                    }
                }
                if let mode = settings.indentOverrides[ext] {
                    let label = mode == 1 ? "spaces" : "tabs"
                    let bytes = Array(label.utf8)
                    ("indent." + ext).withCString { key in
                        bytes.withUnsafeBufferPointer { bp in
                            brd_ini_w_key_escaped(&writer, key,
                                                  bp.baseAddress, bp.count)
                        }
                    }
                }
                if let on = settings.vspaceOverrides[ext] {
                    ("vspace." + ext).withCString {
                        brd_ini_w_key_i32(&writer, $0, on ? 1 : 0)
                    }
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
        brd_ini_w_section(&writer, "settings")
        brd_ini_w_key_i32(&writer, "reload_on_activate", settings.reloadMode)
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

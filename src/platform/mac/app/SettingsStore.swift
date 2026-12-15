import Bred4Core
import Foundation

/* View preferences that survive a restart. The core owns the INI text
 * form; this store owns the Application Support path, the file access and
 * the value clamping (see check_fs_policy_mac.cmake for the FS policy). */
struct MacSettings {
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

final class SettingsStore {
    private(set) var values = MacSettings()
    private let fileURL: URL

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
        load()
    }

    func update(_ mutate: (inout MacSettings) -> Void) {
        mutate(&values)
        clamp()
        save()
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

    private func clamp() {
        values.fontPt = min(max(values.fontPt, 6), 72)
        values.theme = min(max(values.theme, 0), 2)
        values.printMarginXmm = PrintMargins.clamp(values.printMarginXmm)
        values.printMarginYmm = PrintMargins.clamp(values.printMarginYmm)
        let langMax = Int32(BRD_LANG_COUNT.rawValue)
        values.vspaceOverrides = values.vspaceOverrides.filter {
            Self.storedExtension($0.key) != nil
        }
        values.syntaxOverrides = values.syntaxOverrides.filter {
            Self.storedExtension($0.key) != nil
                && $0.value >= 0 && $0.value < langMax
        }
        values.diagOverrides = values.diagOverrides.filter {
            Self.storedExtension($0.key) != nil
                && $0.value >= 0 && $0.value <= 2
        }
    }

    private func load() {
        guard let data = try? Data(contentsOf: fileURL), !data.isEmpty,
              let base = data.withUnsafeBytes({ $0.baseAddress }) else { return }
        var reader = BrdIniReader()
        guard brd_ini_r_init(&reader, base.assumingMemoryBound(to: CChar.self),
                             data.count, 1) else { return }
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
                    values.vspaceOverrides[ext] = value != 0
                }
                continue
            }
            if name.hasPrefix("syntax.") {
                if let ext = Self.storedExtension(String(name.dropFirst(7))) {
                    values.syntaxOverrides[ext] = value
                }
                continue
            }
            if name.hasPrefix("diag.") {
                if let ext = Self.storedExtension(String(name.dropFirst(5))) {
                    values.diagOverrides[ext] = value
                }
                continue
            }
            switch name {
            case "line_numbers": values.lineNumbers = value != 0
            case "invisibles": values.invisibles = value != 0
            case "crosshair": values.crosshair = value != 0
            case "highlight_brackets": values.highlightBrackets = value != 0
            case "wrap": values.wrap = value != 0
            case "font_pt": values.fontPt = value
            case "theme": values.theme = value
            case "syntax": values.syntaxEnabled = value != 0
            case "diagnostics": values.diagnosticsEnabled = value != 0
            case "diag_tips": values.diagTips = value != 0
            case "print_syntax_colors": values.printSyntaxColors = value != 0
            case "print_page_numbers": values.printPageNumbers = value != 0
            case "print_margin_x_mm":
                if value >= 0 && value <= PrintMargins.maxMM {
                    values.printMarginXmm = value
                }
            case "print_margin_y_mm":
                if value >= 0 && value <= PrintMargins.maxMM {
                    values.printMarginYmm = value
                }
            default: break
            }
        }
        clamp()
    }

    private func save() {
        var writer = BrdIniWriter()
        brd_ini_w_init(&writer)
        brd_ini_w_header(&writer, 1)
        brd_ini_w_section(&writer, "view")
        brd_ini_w_key_i32(&writer, "line_numbers", values.lineNumbers ? 1 : 0)
        brd_ini_w_key_i32(&writer, "invisibles", values.invisibles ? 1 : 0)
        brd_ini_w_key_i32(&writer, "crosshair", values.crosshair ? 1 : 0)
        brd_ini_w_key_i32(&writer, "highlight_brackets",
                          values.highlightBrackets ? 1 : 0)
        brd_ini_w_key_i32(&writer, "wrap", values.wrap ? 1 : 0)
        brd_ini_w_key_i32(&writer, "font_pt", values.fontPt)
        brd_ini_w_key_i32(&writer, "theme", values.theme)
        if !values.vspaceOverrides.isEmpty {
            brd_ini_w_section(&writer, "indent")
            for (ext, on) in values.vspaceOverrides.sorted(by: { $0.key < $1.key })
                where Self.storedExtension(ext) != nil {
                ("vspace." + ext).withCString {
                    brd_ini_w_key_i32(&writer, $0, on ? 1 : 0)
                }
            }
        }
        brd_ini_w_section(&writer, "syntax")
        brd_ini_w_key_i32(&writer, "syntax", values.syntaxEnabled ? 1 : 0)
        brd_ini_w_key_i32(&writer, "diagnostics",
                         values.diagnosticsEnabled ? 1 : 0)
        brd_ini_w_key_i32(&writer, "diag_tips", values.diagTips ? 1 : 0)
        for (ext, lang) in values.syntaxOverrides.sorted(by: { $0.key < $1.key })
            where Self.storedExtension(ext) != nil {
            ("syntax." + ext).withCString {
                brd_ini_w_key_i32(&writer, $0, lang)
            }
        }
        for (ext, mode) in values.diagOverrides.sorted(by: { $0.key < $1.key })
            where Self.storedExtension(ext) != nil {
            ("diag." + ext).withCString {
                brd_ini_w_key_i32(&writer, $0, mode)
            }
        }
        brd_ini_w_section(&writer, "print")
        brd_ini_w_key_i32(&writer, "print_syntax_colors",
                          values.printSyntaxColors ? 1 : 0)
        brd_ini_w_key_i32(&writer, "print_page_numbers",
                          values.printPageNumbers ? 1 : 0)
        brd_ini_w_key_i32(&writer, "print_margin_x_mm", values.printMarginXmm)
        brd_ini_w_key_i32(&writer, "print_margin_y_mm", values.printMarginYmm)
        var len = 0
        guard let raw = brd_ini_w_finish(&writer, &len) else {
            brd_ini_w_free(&writer)
            return
        }
        let data = Data(bytes: raw, count: len)
        free(raw)
        try? FileManager.default.createDirectory(
            at: fileURL.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        try? data.write(to: fileURL, options: .atomic)
    }
}

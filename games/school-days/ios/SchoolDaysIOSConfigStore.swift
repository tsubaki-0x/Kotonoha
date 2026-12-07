// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
import Foundation
import zlib

/// Reads and writes the exact shared configuration files consumed by the C++
/// School Days HQ runtime on iOS (matching Android SchoolDaysConfigStore):
///   - Documents/settings.json
///   - Documents/save/Config.DAT (DFLT + zlib)
///   - Documents/save/Kotonoha.ini (ContentAspectPreference, AndroidFrameLimit, EnableLxh)
final class SchoolDaysIOSConfigStore {
    static let upscaleNone = 0
    static let upscaleLinear = 1
    static let upscaleMetalFX = 3
    static let upscaleAuto = 4

    struct Snapshot: Equatable {
        var vsync: Bool = true
        var contentAspectPreference: Int = 0 // 0=Auto, 1=4:3, 2=16:9
        var frameLimit: Int = 0 // 0=Unlimited, 30, 60

        var renderScale: Double = 0.75
        var upscaleBackend: Int = SchoolDaysIOSConfigStore.upscaleAuto
        var upscaleFactor: Double = 1.0

        var bgmVolume: Int = 5
        var seVolume: Int = 5
        var voiceVolume: Int = 5
        var menVoice: Bool = true
        var mute: Bool = false
        var masterVolume: Double = 1.0
        var movieVolume: Double = 1.0

        var textView: Bool = true
        var skip: Bool = false
        var superSkip: Bool = false
        var autoDraw: Bool = true
        var autoMode: Bool = false
        var swapControllerAB: Bool = false
        var enableForcedSubtitles: Bool = true
        var enableLxh: Bool? = nil
        var discordPresence: Bool = false

        var launcherMusic: Bool = true

        func retailEquals(_ other: Snapshot) -> Bool {
            bgmVolume == other.bgmVolume &&
            seVolume == other.seVolume &&
            voiceVolume == other.voiceVolume &&
            menVoice == other.menVoice &&
            mute == other.mute &&
            textView == other.textView &&
            skip == other.skip &&
            superSkip == other.superSkip &&
            autoDraw == other.autoDraw &&
            autoMode == other.autoMode
        }
    }

    let documentsRoot: URL
    let saveRoot: URL

    init(documentsRoot: URL? = nil) {
        let base = documentsRoot ?? FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
        self.documentsRoot = base
        self.saveRoot = base.appendingPathComponent("save", isDirectory: true)
    }

    var settingsURL: URL { documentsRoot.appendingPathComponent("settings.json") }
    var configDatURL: URL { saveRoot.appendingPathComponent("Config.DAT") }
    var kotonohaIniURL: URL { saveRoot.appendingPathComponent("Kotonoha.ini") }
    var discordPresenceURL: URL { documentsRoot.appendingPathComponent("discord-presence.txt") }

    static func retailLinearGain(_ level: Int) -> Double {
        let clamped = max(0, min(10, level))
        let nativeMaster = Double(11 - clamped) * (-1.0)
        if nativeMaster <= -11.0 { return 0.0 }
        if nativeMaster >= -1.0 { return 1.0 }
        let hundredthDb = max(-10000, min(0, Int((nativeMaster * 175.0).rounded())))
        if hundredthDb <= -10000 { return 0.0 }
        if hundredthDb >= 0 { return 1.0 }
        return pow(10.0, Double(hundredthDb) / 2000.0)
    }

    func load(launcherMusicDefault: Bool) -> Snapshot {
        var s = Snapshot()
        s.launcherMusic = launcherMusicDefault
        loadSettingsJson(&s)
        loadConfigDat(&s)
        loadKotonohaIni(&s)
        loadDiscordPresence(&s)
        return s
    }

    func save(next: Snapshot, previous: Snapshot, clearTranslationPath: Bool) throws {
        try FileManager.default.createDirectory(at: documentsRoot, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: saveRoot, withIntermediateDirectories: true)
        try saveSettingsJson(next, clearTranslationPath: clearTranslationPath)
        if FileManager.default.fileExists(atPath: configDatURL.path) || !next.retailEquals(previous) {
            try saveConfigDat(next)
        }
        try saveKotonohaIni(next)
        if next.discordPresence != previous.discordPresence ||
           FileManager.default.fileExists(atPath: discordPresenceURL.path) {
            try saveDiscordPresence(next.discordPresence)
        }
    }

    private func loadDiscordPresence(_ s: inout Snapshot) {
        guard let data = try? Data(contentsOf: discordPresenceURL),
              data.count == 3,
              let text = String(data: data, encoding: .utf8) else {
            s.discordPresence = false
            return
        }
        s.discordPresence = (text == "on\n")
    }

    private func saveDiscordPresence(_ enabled: Bool) throws {
        let payload = enabled ? "on\n" : "off\n"
        try writeAtomic(discordPresenceURL, data: Data(payload.utf8))
    }

    private func loadSettingsJson(_ s: inout Snapshot) {
        guard let data = try? Data(contentsOf: settingsURL),
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return
        }
        if let v = obj["vsync"] as? Bool { s.vsync = v }
        if let v = obj["renderScale"] as? Double { s.renderScale = min(1.0, max(0.25, v)) }
        if let v = obj["upscaler"] as? Int {
            if [Self.upscaleNone, Self.upscaleLinear, Self.upscaleMetalFX, Self.upscaleAuto].contains(v) {
                s.upscaleBackend = v
            }
        }
        if let v = obj["factor"] as? Double { s.upscaleFactor = min(4.0, max(1.0, v)) }
        if let v = obj["masterVolume"] as? Double { s.masterVolume = min(1.0, max(0.0, v)) }
        if let v = obj["masterMuted"] as? Bool { s.mute = v }
        if let v = obj["swapControllerAB"] as? Bool { s.swapControllerAB = v }
        if let v = obj["enableForcedSubtitles"] as? Bool { s.enableForcedSubtitles = v }
        if let ch = obj["channelVolumes"] as? [String: Any],
           let mv = ch["Movie"] as? Double {
            s.movieVolume = min(1.0, max(0.0, mv))
        }
    }

    private func saveSettingsJson(_ s: Snapshot, clearTranslationPath: Bool) throws {
        var obj: [String: Any]
        if let data = try? Data(contentsOf: settingsURL),
           let existing = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            obj = existing
        } else {
            obj = [
                "version": 1,
                "width": 1280,
                "height": 720,
                "display": 0,
                "resizable": true,
                "debugUIScale": 1.0,
                "logPriority": 3,
                "shaderFiles": "",
                "assetOverlays": [String: String](),
                "assetOverlayName": "",
                "translationPath": "",
                "fontPath": "",
                "vnFontPath": ""
            ]
        }
        obj["version"] = 1
        obj["mode"] = 1 // WindowMode::Borderless
        obj["display"] = 0
        obj["vsync"] = s.vsync
        obj["renderScale"] = min(1.0, max(0.25, s.renderScale))
        obj["renderer"] = "metal"
        obj["upscaler"] = s.upscaleBackend
        obj["factor"] = min(4.0, max(1.0, s.upscaleFactor))
        obj["masterVolume"] = min(1.0, max(0.0, s.masterVolume))
        obj["masterMuted"] = s.mute
        obj["swapControllerAB"] = s.swapControllerAB
        obj["enableForcedSubtitles"] = s.enableForcedSubtitles
        if clearTranslationPath {
            obj["translationPath"] = ""
        }
        var channels = (obj["channelVolumes"] as? [String: Any]) ?? [:]
        channels["BGM"] = Self.retailLinearGain(s.bgmVolume)
        channels["SE"] = Self.retailLinearGain(s.seVolume)
        channels["Voice"] = Self.retailLinearGain(s.voiceVolume)
        channels["Movie"] = min(1.0, max(0.0, s.movieVolume))
        obj["channelVolumes"] = channels
        let encoded = try JSONSerialization.data(withJSONObject: obj, options: [.prettyPrinted, .sortedKeys])
        try writeAtomic(settingsURL, data: encoded)
    }

    private func loadConfigDat(_ s: inout Snapshot) {
        guard let raw = try? Data(contentsOf: configDatURL),
              let text = Self.decodeConfigDat(raw) else {
            return
        }
        for line in text.split(separator: "\n", omittingEmptySubsequences: false) {
            guard let (key, valStr) = Self.extractConfigLine(String(line)),
                  let val = Int(valStr) else { continue }
            switch key {
            case "VoiceVolume": if (0...10).contains(val) { s.voiceVolume = val }
            case "BgmVolume": if (0...10).contains(val) { s.bgmVolume = val }
            case "SeVolume": if (0...10).contains(val) { s.seVolume = val }
            case "TextView": s.textView = val != 0
            case "MenVoice": s.menVoice = val != 0
            case "Mute": s.mute = val != 0
            case "Skip": s.skip = val != 0
            case "AutoDraw": s.autoDraw = val != 0
            case "AutoMode": s.autoMode = val != 0
            case "SuperSkip": s.superSkip = val != 0
            default: break
            }
        }
    }

    private func saveConfigDat(_ s: Snapshot) throws {
        var lines: [String] = []
        if let raw = try? Data(contentsOf: configDatURL),
           let existing = Self.decodeConfigDat(raw), !existing.isEmpty {
            let trimmed = existing.hasSuffix("\n") ? String(existing.dropLast()) : existing
            if !trimmed.isEmpty {
                lines = trimmed.split(separator: "\n", omittingEmptySubsequences: false).map(String.init)
            }
        }
        Self.setConfigKey(&lines, "VoiceVolume", "\(max(0, min(10, s.voiceVolume)))")
        Self.setConfigKey(&lines, "BgmVolume", "\(max(0, min(10, s.bgmVolume)))")
        Self.setConfigKey(&lines, "SeVolume", "\(max(0, min(10, s.seVolume)))")
        Self.setConfigKey(&lines, "TextView", s.textView ? "1" : "0")
        Self.setConfigKey(&lines, "MenVoice", s.menVoice ? "1" : "0")
        Self.setConfigKey(&lines, "Mute", s.mute ? "1" : "0")
        Self.setConfigKey(&lines, "Skip", s.skip ? "1" : "0")
        Self.setConfigKey(&lines, "AutoDraw", s.autoDraw ? "1" : "0")
        Self.setConfigKey(&lines, "AutoMode", s.autoMode ? "1" : "0")
        Self.setConfigKey(&lines, "SuperSkip", s.superSkip ? "1" : "0")
        let logical = lines.joined(separator: "\n") + "\n"
        let encoded = try Self.encodeConfigDat(logical)
        try writeAtomic(configDatURL, data: encoded)
    }

    private func loadKotonohaIni(_ s: inout Snapshot) {
        guard let text = try? String(contentsOf: kotonohaIniURL, encoding: .utf8) else { return }
        for raw in text.components(separatedBy: .newlines) {
            let line = raw.trimmingCharacters(in: .whitespaces)
            if line.hasPrefix("ContentAspectPreference="),
               let v = Int(line.dropFirst("ContentAspectPreference=".count)),
               (0...2).contains(v) {
                s.contentAspectPreference = v
            } else if line.hasPrefix("AndroidFrameLimit="),
                      let v = Int(line.dropFirst("AndroidFrameLimit=".count)) {
                s.frameLimit = (v == 30 || v == 60) ? v : 0
            } else if line.hasPrefix("EnableLxh=") {
                let v = String(line.dropFirst("EnableLxh=".count)).trimmingCharacters(in: .whitespaces).lowercased()
                if v == "1" || v == "true" { s.enableLxh = true }
                else if v == "0" || v == "false" { s.enableLxh = false }
            }
        }
    }

    private func saveKotonohaIni(_ s: Snapshot) throws {
        var lines: [String] = []
        if let text = try? String(contentsOf: kotonohaIniURL, encoding: .utf8) {
            lines = text.components(separatedBy: .newlines).filter { !$0.isEmpty }
        }
        Self.setIniKey(&lines, "ContentAspectPreference", "\(max(0, min(2, s.contentAspectPreference)))")
        Self.setIniKey(&lines, "AndroidFrameLimit", "\(s.frameLimit == 30 || s.frameLimit == 60 ? s.frameLimit : 0)")
        if let lxh = s.enableLxh {
            Self.setIniKey(&lines, "EnableLxh", lxh ? "1" : "0")
        } else {
            lines.removeAll { $0.trimmingCharacters(in: .whitespaces).hasPrefix("EnableLxh=") }
        }
        let body = lines.joined(separator: "\n") + "\n"
        try writeAtomic(kotonohaIniURL, data: Data(body.utf8))
    }

    private static func setIniKey(_ lines: inout [String], _ key: String, _ value: String) {
        let prefix = key + "="
        if let idx = lines.firstIndex(where: { $0.hasPrefix(prefix) }) {
            lines[idx] = prefix + value
        } else {
            lines.append(prefix + value)
        }
    }

    private static func extractConfigLine(_ rawLine: String) -> (String, String)? {
        let line = rawLine.hasSuffix("\r") ? String(rawLine.dropLast()) : rawLine
        guard line.count >= 6, line.first == "[", line.last == "\"" else { return nil }
        guard let closeIdx = line.firstIndex(of: "]") else { return nil }
        let afterClose = line.index(after: closeIdx)
        guard afterClose < line.endIndex, line[afterClose] == "=" else { return nil }
        let quoteIdx = line.index(after: afterClose)
        guard quoteIdx < line.endIndex, line[quoteIdx] == "\"" else { return nil }
        let key = String(line[line.index(after: line.startIndex)..<closeIdx])
        let valStart = line.index(after: quoteIdx)
        let valEnd = line.index(before: line.endIndex)
        guard !key.isEmpty, valStart <= valEnd else { return nil }
        return (key, String(line[valStart..<valEnd]))
    }

    private static func setConfigKey(_ lines: inout [String], _ key: String, _ value: String) {
        let formatted = "[\(key)]=\"\(value)\""
        if let idx = lines.firstIndex(where: { extractConfigLine($0)?.0 == key }) {
            lines[idx] = formatted
        } else {
            lines.append(formatted)
        }
    }

    private static func decodeConfigDat(_ bytes: Data) -> String? {
        guard !bytes.isEmpty else { return nil }
        if bytes.count >= 4 && bytes[0] == 0x44 && bytes[1] == 0x46 && bytes[2] == 0x4C && bytes[3] == 0x54 {
            let compressed = bytes.subdata(in: 4..<bytes.count)
            guard !compressed.isEmpty else { return nil }
            var stream = z_stream()
            guard inflateInit_(&stream, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size)) == Z_OK else {
                return nil
            }
            defer { inflateEnd(&stream) }
            var output = Data()
            var chunk = [UInt8](repeating: 0, count: 4096)
            let ok: Bool = compressed.withUnsafeBytes { srcBuf in
                guard let base = srcBuf.baseAddress else { return false }
                stream.next_in = UnsafeMutablePointer<Bytef>(mutating: base.assumingMemoryBound(to: Bytef.self))
                stream.avail_in = uInt(compressed.count)
                let chunkCapacity = chunk.count
                while true {
                    let status: Int32 = chunk.withUnsafeMutableBytes { dstBuf in
                        stream.next_out = dstBuf.baseAddress!.assumingMemoryBound(to: Bytef.self)
                        stream.avail_out = uInt(chunkCapacity)
                        return inflate(&stream, Z_NO_FLUSH)
                    }
                    let produced = chunkCapacity - Int(stream.avail_out)
                    if produced > 0 {
                        output.append(chunk, count: produced)
                        if output.count > 1024 * 1024 { return false }
                    }
                    if status == Z_STREAM_END { return true }
                    if status != Z_OK { return false }
                }
            }
            return ok ? String(data: output, encoding: .isoLatin1) : nil
        }
        return String(data: bytes, encoding: .isoLatin1)
    }

    private static func encodeConfigDat(_ logical: String) throws -> Data {
        guard let raw = logical.data(using: .isoLatin1) else {
            throw NSError(domain: "SchoolDaysIOSConfigStore", code: -1,
                          userInfo: [NSLocalizedDescriptionKey: "ISO-8859-1 encode failed"])
        }
        var bound = compressBound(uLong(raw.count))
        var dest = Data(count: Int(bound))
        let result: Int32 = dest.withUnsafeMutableBytes { dstBuf in
            raw.withUnsafeBytes { srcBuf in
                compress2(
                    dstBuf.baseAddress!.assumingMemoryBound(to: Bytef.self),
                    &bound,
                    srcBuf.baseAddress!.assumingMemoryBound(to: Bytef.self),
                    uLong(raw.count),
                    Z_DEFAULT_COMPRESSION
                )
            }
        }
        guard result == Z_OK else {
            throw NSError(domain: "SchoolDaysIOSConfigStore", code: Int(result),
                          userInfo: [NSLocalizedDescriptionKey: "zlib compression failed"])
        }
        var out = Data("DFLT".utf8)
        out.append(dest.prefix(Int(bound)))
        return out
    }

    private func writeAtomic(_ target: URL, data: Data) throws {
        try FileManager.default.createDirectory(at: target.deletingLastPathComponent(),
                                                withIntermediateDirectories: true)
        try data.write(to: target, options: [.atomic])
    }
}

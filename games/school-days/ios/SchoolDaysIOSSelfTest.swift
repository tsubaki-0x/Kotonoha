// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
#if !KOTONOHA_DISTRIBUTION_BUILD
import Foundation

/// Synthetic self-test suite executed inside a booted iOS Simulator via
/// `--ios-selftest` (non-DIST builds only) using exclusively synthetic fixtures.
@objc(SchoolDaysIOSSelfTestRunner)
public final class SchoolDaysIOSSelfTestRunner: NSObject {
    @objc
    public static func runAll() -> Bool {
        let fm = FileManager.default
        let baseTmp = fm.temporaryDirectory.appendingPathComponent(
            "kotonoha-ios-selftest-\(UUID().uuidString)", isDirectory: true
        )
        defer { try? fm.removeItem(at: baseTmp) }
        do {
            try fm.createDirectory(at: baseTmp, withIntermediateDirectories: true)
            try testConfigStoreRoundTrip(in: baseTmp)
            try testIdempotentProvisioning(in: baseTmp)
            try testCaseInsensitiveFolderAndTranslations(in: baseTmp)
            try testFiveLanguageCompleteness()
            try testKeychainProbe()
            if SchoolDaysIOSRunNativeSelfTest() == 0 {
                fputs("[SchoolDaysIOSSelfTest] FAIL: native audio/touch self-test failed\n", stderr)
                return false
            }
            fputs("[SchoolDaysIOSSelfTest] ALL_PASS\n", stdout)
            fflush(stdout)
            return true
        } catch {
            fputs("[SchoolDaysIOSSelfTest] FAIL: \(error)\n", stderr)
            fflush(stderr)
            return false
        }
    }

    private static func expect(_ condition: Bool, _ msg: String) throws {
        if !condition {
            throw NSError(domain: "SchoolDaysIOSSelfTest", code: 1,
                          userInfo: [NSLocalizedDescriptionKey: msg])
        }
    }

    private static func testConfigStoreRoundTrip(in tmp: URL) throws {
        let docs = tmp.appendingPathComponent("docs", isDirectory: true)
        let store = SchoolDaysIOSConfigStore(documentsRoot: docs)
        let initial = store.load(launcherMusicDefault: true)
        try expect(initial.discordPresence == false, "Discord RPC must default to OFF")
        try expect(initial.renderScale == 0.75, "Default renderScale must be 0.75")

        var next = initial
        next.vsync = false
        next.contentAspectPreference = 2
        next.frameLimit = 60
        next.renderScale = 0.85
        next.upscaleBackend = SchoolDaysIOSConfigStore.upscaleLinear
        next.upscaleFactor = 1.5
        next.bgmVolume = 7
        next.seVolume = 3
        next.voiceVolume = 9
        next.menVoice = false
        next.mute = true
        next.masterVolume = 0.8
        next.movieVolume = 0.65
        next.textView = false
        next.skip = true
        next.superSkip = true
        next.autoDraw = false
        next.autoMode = true
        next.swapControllerAB = true
        next.enableForcedSubtitles = false
        next.enableLxh = true
        next.discordPresence = true

        try store.save(next: next, previous: initial, clearTranslationPath: true)

        // Verify Config.DAT begins with retail DFLT zlib header.
        let configBytes = try Data(contentsOf: store.configDatURL)
        try expect(configBytes.count > 8 && configBytes.prefix(4) == Data("DFLT".utf8),
                   "Config.DAT must use DFLT zlib framing")
        // Verify discord-presence.txt exact byte contract ("on\n").
        let rpcBytes = try Data(contentsOf: store.discordPresenceURL)
        try expect(rpcBytes == Data("on\n".utf8), "discord-presence.txt must be 'on\\n'")

        let reloaded = SchoolDaysIOSConfigStore(documentsRoot: docs).load(launcherMusicDefault: true)
        try expect(reloaded.vsync == false, "vsync round-trip")
        try expect(reloaded.contentAspectPreference == 2, "aspect round-trip")
        try expect(reloaded.frameLimit == 60, "frameLimit round-trip")
        try expect(abs(reloaded.renderScale - 0.85) < 0.001, "renderScale round-trip")
        try expect(reloaded.upscaleBackend == SchoolDaysIOSConfigStore.upscaleLinear, "upscaler round-trip")
        try expect(abs(reloaded.upscaleFactor - 1.5) < 0.001, "factor round-trip")
        try expect(reloaded.bgmVolume == 7 && reloaded.seVolume == 3 && reloaded.voiceVolume == 9, "retail volumes round-trip")
        try expect(reloaded.menVoice == false && reloaded.mute == true, "menVoice/mute round-trip")
        try expect(reloaded.textView == false && reloaded.skip == true && reloaded.superSkip == true, "text/skip round-trip")
        try expect(reloaded.autoDraw == false && reloaded.autoMode == true, "auto round-trip")
        try expect(reloaded.swapControllerAB == true && reloaded.enableForcedSubtitles == false, "engine flags round-trip")
        try expect(reloaded.enableLxh == true, "enableLxh round-trip")
        try expect(reloaded.discordPresence == true, "discordPresence round-trip")

        // Turn Discord presence back OFF and verify "off\n" atomic update.
        var offSnap = reloaded
        offSnap.discordPresence = false
        try store.save(next: offSnap, previous: reloaded, clearTranslationPath: false)
        let offBytes = try Data(contentsOf: store.discordPresenceURL)
        try expect(offBytes == Data("off\n".utf8), "discord-presence.txt must be 'off\\n'")
        fputs("[SchoolDaysIOSSelfTest] PASS: ConfigStore (settings.json + DFLT/zlib Config.DAT + Kotonoha.ini + discord-presence.txt)\n", stdout)
    }

    private static func testIdempotentProvisioning(in tmp: URL) throws {
        let fm = FileManager.default
        let src = tmp.appendingPathComponent("prov-src", isDirectory: true)
        let dst = tmp.appendingPathComponent("prov-dst", isDirectory: true)
        try fm.createDirectory(at: src.appendingPathComponent("game-assets"), withIntermediateDirectories: true)
        try fm.createDirectory(at: src.appendingPathComponent("translations/jsons"), withIntermediateDirectories: true)
        try Data("ROUTE_ORIG".utf8).write(to: src.appendingPathComponent("game-assets/school-days-hq.ktnroute"))
        try Data("{\"orig\":true}".utf8).write(to: src.appendingPathComponent("translations/jsons/en.json"))

        try SchoolDaysIOSProvisioning.copyMissingTree(from: src, to: dst)
        let routeDst = dst.appendingPathComponent("game-assets/school-days-hq.ktnroute")
        let jsonDst = dst.appendingPathComponent("translations/jsons/en.json")
        try expect(try Data(contentsOf: routeDst) == Data("ROUTE_ORIG".utf8), "Initial route copy failed")
        try expect(try Data(contentsOf: jsonDst) == Data("{\"orig\":true}".utf8), "Initial JSON copy failed")

        // User edits en.json and deletes ktnroute -> second pass must preserve edit and restore deleted file.
        try Data("{\"user_edit\":true}".utf8).write(to: jsonDst)
        try fm.removeItem(at: routeDst)
        try SchoolDaysIOSProvisioning.copyMissingTree(from: src, to: dst)
        try expect(try Data(contentsOf: jsonDst) == Data("{\"user_edit\":true}".utf8), "Provisioning overwrote user edit!")
        try expect(try Data(contentsOf: routeDst) == Data("ROUTE_ORIG".utf8), "Provisioning failed to restore missing file")

        // Verify safe hash-matched upgrade replaces untouched official v1.0.1 files
        // while still preserving custom user edits.
        let ptSrc = src.appendingPathComponent("translations/jsons/pt-BR.json")
        let ptDst = dst.appendingPathComponent("translations/jsons/pt-BR.json")
        try Data("{\"v\":\"1.0.2\"}".utf8).write(to: ptSrc)
        try Data("{\"v\":\"1.0.1-official\"}".utf8).write(to: ptDst)
        let oldOfficialHash = try SchoolDaysIOSProvisioning.sha256Hex(of: ptDst)
        try SchoolDaysIOSProvisioning.copyMissingTree(
            from: src,
            to: dst,
            supersededHashes: ["translations/jsons/pt-BR.json": [oldOfficialHash]]
        )
        try expect(try Data(contentsOf: ptDst) == Data("{\"v\":\"1.0.2\"}".utf8), "Provisioning failed to upgrade superseded official file")
        try expect(try Data(contentsOf: jsonDst) == Data("{\"user_edit\":true}".utf8), "Provisioning overwrote user edit during upgrade!")
        fputs("[SchoolDaysIOSSelfTest] PASS: Provisioning idempotency & hash-matched safe upgrade\n", stdout)
    }

    private static func testCaseInsensitiveFolderAndTranslations(in tmp: URL) throws {
        let fm = FileManager.default
        let root = tmp.appendingPathComponent("game-root", isDirectory: true)
        // Use lowercase 'packs' to exercise case-insensitive lookup on iOS APFS.
        let packs = root.appendingPathComponent("packs", isDirectory: true)
        let gameAssets = root.appendingPathComponent("game-assets", isDirectory: true)
        let scripts = root.appendingPathComponent("translations/scripts", isDirectory: true)
        let jsons = root.appendingPathComponent("translations/jsons", isDirectory: true)
        try fm.createDirectory(at: packs, withIntermediateDirectories: true)
        try fm.createDirectory(at: gameAssets, withIntermediateDirectories: true)
        try fm.createDirectory(at: scripts, withIntermediateDirectories: true)
        try fm.createDirectory(at: jsons, withIntermediateDirectories: true)

        for name in SchoolDaysIOSFolderReport.retailPackNames() {
            try Data([0x47, 0x50, 0x4B, 0x31]).write(to: packs.appendingPathComponent(name.lowercased()))
        }
        try Data([0x47, 0x50, 0x4B, 0x31]).write(to: packs.appendingPathComponent("lxh.gpk"))
        try Data("ROUTE".utf8).write(to: gameAssets.appendingPathComponent("school-days-hq.ktnroute"))
        try Data("STYLE".utf8).write(to: gameAssets.appendingPathComponent("styles.ass"))
        try Data("BR".utf8).write(to: scripts.appendingPathComponent("Script - Brazilian.GPK"))
        try Data("BRLXH".utf8).write(to: scripts.appendingPathComponent("pt-BR-lxh.GPK"))
        try Data("{}".utf8).write(to: jsons.appendingPathComponent("en.json"))

        let report = SchoolDaysIOSFolderReport.inspect(rootURL: root)
        try expect(report.retailPackCount == 29, "Expected 29 retail packs in lowercase packs/, got \(report.retailPackCount)")
        try expect(report.hasLxhPack, "Expected lowercase lxh.gpk detected")
        try expect(report.missing.isEmpty, "Unexpected missing items: \(report.missing)")
        try expect(report.baseGpkLanguages.contains("en") && report.baseGpkLanguages.contains("pt-BR"), "Expected en & pt-BR GPK locales")
        try expect(report.supportsLxh(for: "gpk:pt-BR"), "Expected pt-BR LxH GPK support")
        try expect(report.baseJsonLanguages.contains("en"), "Expected en JSON locale")

        let directReport = SchoolDaysIOSFolderReport.inspect(rootURL: packs)
        try expect(directReport.selectedPacksDirectly, "Expected selectedPacksDirectly when selecting packs/ directly")
        fputs("[SchoolDaysIOSSelfTest] PASS: FolderReport (case-insensitive packs/, 29 GPKs + LxH + GPK/JSON locales)\n", stdout)
    }

    private static func testFiveLanguageCompleteness() throws {
        let keys = [
            "title_launcher", "title_options", "play", "options", "quit",
            "tab_display", "tab_graphics", "tab_audio", "tab_general", "tab_language", "tab_files",
            "discord_heading", "discord_enable", "discord_link", "discord_unlink",
            "discord_linked", "discord_unlinked", "discord_sdk_unavailable", "discord_note"
        ]
        for lang in SchoolDaysUILanguage.allCases {
            let s = SchoolDaysStrings(lang: lang)
            for k in keys {
                let val = s.t(k)
                try expect(!val.isEmpty && val != k, "Missing/fallback key '\(k)' for \(lang.rawValue)")
            }
        }
        fputs("[SchoolDaysIOSSelfTest] PASS: 5-language launcher localization completeness\n", stdout)
    }

    private static func testKeychainProbe() throws {
        // Simulator Keychain works without entitlements in standard Simulator runs,
        // or returns errSecMissingEntitlement (-34018) on unsigned bundles without keychain-access-groups.
        // Verify it runs cleanly without crashing regardless of signing entitlement.
        let ok = SchoolDaysIOSDiscordTestKeychain()
        fputs("[SchoolDaysIOSSelfTest] INFO: Keychain probe returned \(ok) (0 expected only if unsigned Simulator lacks keychain entitlement)\n", stdout)
        try expect(SchoolDaysIOSDiscordSdkCompiled() == 0 || SchoolDaysIOSDiscordSdkCompiled() == 1, "SDK compiled flag valid")
    }
}
#endif

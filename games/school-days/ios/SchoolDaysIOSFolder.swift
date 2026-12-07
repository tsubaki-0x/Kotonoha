// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
import Foundation
import UIKit
import UniformTypeIdentifiers

/// Inspects a user-authorized SchoolDaysHQ folder (either a security-scoped
/// UIDocumentPicker bookmark or Documents/SchoolDaysHQ) with exact validation
/// parity to Android's SchoolDaysFolder.java. Never duplicates the 29 GPKs.
struct SchoolDaysIOSFolderReport {
    static let supportedLocales = ["en", "pt-BR", "es", "ru", "zh-CN"]

    let rootURL: URL
    let missing: [String]
    let baseJsonLanguages: [String]
    let languages: [String]
    let incompleteJsonLanguages: [String]
    let baseGpkLanguages: [String]
    let gpkLanguages: [String]
    let selectedPacksDirectly: Bool
    let hasStylesAss: Bool
    let hasForcedSubtitles: Bool
    let hasOverlay: Bool
    let retailPackCount: Int
    let hasLxhPack: Bool
    let hasLegacyChineseGpk: Bool
    let routeURL: URL?
    let stylesURL: URL?
    let forcedSubtitlesURL: URL?
    let overlayURL: URL?
    let jsonFilesByLocale: [String: URL]
    let bannerImage: UIImage?

    static func gpkScriptFilename(for locale: String) -> String? {
        switch locale {
        case "en": return nil
        case "pt-BR": return "Script - Brazilian.GPK"
        case "es": return "Script - Spanish.GPK"
        case "ru": return "Script - Russian.GPK"
        case "zh-CN": return "Script - chinese-compatible.GPK"
        default: return nil
        }
    }

    static func gpkLxhFilename(for locale: String) -> String { "\(locale)-lxh.GPK" }

    static func retailPackNames() -> [String] {
        var names = ["BGM.GPK", "Ini.GPK", "Script.GPK", "SysSe.GPK", "System.GPK"]
        for prefix in ["Event", "Movie", "Se", "Voice"] {
            for i in 0..<6 { names.append("\(prefix)0\(i).GPK") }
        }
        return names
    }

    static func formatSelection(backend: String, locale: String) -> String { "\(backend):\(locale)" }
    static func isGpkSelection(_ selection: String) -> Bool { selection.hasPrefix("gpk:") }
    static func selectionLocale(_ selection: String) -> String {
        if let idx = selection.firstIndex(of: ":") {
            return String(selection[selection.index(after: idx)...])
        }
        return selection
    }

    func supportsSelection(_ selection: String) -> Bool {
        let loc = Self.selectionLocale(selection)
        return Self.isGpkSelection(selection)
            ? baseGpkLanguages.contains(loc)
            : baseJsonLanguages.contains(loc)
    }

    func supportsLxh(for selection: String) -> Bool {
        guard hasLxhPack else { return false }
        let loc = Self.selectionLocale(selection)
        return Self.isGpkSelection(selection)
            ? gpkLanguages.contains(loc)
            : (languages.contains(loc) || (loc == "es" && baseJsonLanguages.contains("es")))
    }

    func defaultSelection() -> String? {
        if baseGpkLanguages.contains("pt-BR") { return Self.formatSelection(backend: "gpk", locale: "pt-BR") }
        if baseGpkLanguages.contains("en") { return Self.formatSelection(backend: "gpk", locale: "en") }
        if let first = baseGpkLanguages.first { return Self.formatSelection(backend: "gpk", locale: first) }
        if baseJsonLanguages.contains("pt-BR") { return Self.formatSelection(backend: "json", locale: "pt-BR") }
        if let first = baseJsonLanguages.first { return Self.formatSelection(backend: "json", locale: first) }
        return nil
    }

    func translationJsonURL(for locale: String) -> URL? {
        if let discovered = jsonFilesByLocale[locale] { return discovered }
        let organized = rootURL.appendingPathComponent("translations/jsons/\(locale).json")
        if FileManager.default.fileExists(atPath: organized.path) { return organized }
        let flat = rootURL.appendingPathComponent("translations/\(locale).json")
        if FileManager.default.fileExists(atPath: flat.path) { return flat }
        return nil
    }

    static func inspect(rootURL: URL) -> SchoolDaysIOSFolderReport {
        let fm = FileManager.default

        func childMap(_ dir: URL) -> [String: URL] {
            guard let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: [.isDirectoryKey, .fileSizeKey]) else {
                return [:]
            }
            var map: [String: URL] = [:]
            for item in items { map[item.lastPathComponent] = item }
            return map
        }

        func isNonEmptyFile(_ url: URL?) -> Bool {
            guard let url else { return false }
            var isDir: ObjCBool = false
            guard fm.fileExists(atPath: url.path, isDirectory: &isDir), !isDir.boolValue else { return false }
            let size = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
            return size > 0
        }

        func isDirURL(_ url: URL?) -> Bool {
            guard let url else { return false }
            var isDir: ObjCBool = false
            return fm.fileExists(atPath: url.path, isDirectory: &isDir) && isDir.boolValue
        }

        func findDir(_ entries: [String: URL], named target: String) -> URL? {
            if let exact = entries[target], isDirURL(exact) { return exact }
            let lower = target.lowercased()
            var match: URL? = nil
            for (name, url) in entries where name.lowercased() == lower && isDirURL(url) {
                if match != nil { return nil } // reject ambiguous case collision
                match = url
            }
            return match
        }

        let rootEntries = childMap(rootURL)
        let packsDir = findDir(rootEntries, named: "Packs")
        let packsEntries = packsDir != nil ? childMap(packsDir!) : [:]

        func indexLower(_ entries: [String: URL]) -> [String: URL] {
            var out: [String: URL] = [:]
            for (name, url) in entries where isNonEmptyFile(url) {
                let key = name.lowercased()
                if out[key] != nil { out[key] = nil } else { out[key] = url }
            }
            return out
        }

        let rootPacks = indexLower(rootEntries)
        let selectedDirectly = packsEntries.isEmpty &&
            (rootPacks["script.gpk"] != nil || rootPacks["system.gpk"] != nil || rootPacks["lxh.gpk"] != nil)

        let archives = indexLower(packsEntries)
        var missing: [String] = []
        var foundRetail = 0
        if packsEntries.isEmpty {
            missing.append("Packs/")
        } else {
            for name in retailPackNames() {
                if archives[name.lowercased()] != nil {
                    foundRetail += 1
                } else {
                    missing.append(name)
                }
            }
        }
        let hasLxhPack = archives["lxh.gpk"] != nil

        func findFile(_ entries: [String: URL], named target: String) -> URL? {
            if let exact = entries[target], isNonEmptyFile(exact) { return exact }
            let lower = target.lowercased()
            var match: URL? = nil
            for (name, url) in entries where name.lowercased() == lower && isNonEmptyFile(url) {
                if match != nil { return nil }
                match = url
            }
            return match
        }

        let gameAssetsDir = findDir(rootEntries, named: "game-assets")
        let gameAssetsEntries = gameAssetsDir != nil ? childMap(gameAssetsDir!) : [:]
        var routeURL = findFile(gameAssetsEntries, named: "school-days-hq.ktnroute")
        if routeURL == nil,
           let bundled = Bundle.main.resourceURL?.appendingPathComponent("game-assets/school-days-hq.ktnroute"),
           isNonEmptyFile(bundled) {
            routeURL = bundled
        }
        if routeURL == nil { missing.append("game-assets/school-days-hq.ktnroute") }

        var stylesURL = findFile(gameAssetsEntries, named: "styles.ass")
        if stylesURL == nil,
           let bundled = Bundle.main.resourceURL?.appendingPathComponent("game-assets/styles.ass"),
           isNonEmptyFile(bundled) {
            stylesURL = bundled
        }

        let forcedSubtitlesURL = findDir(gameAssetsEntries, named: "forced_subtitles")
            ?? findDir(rootEntries, named: "forced_subtitles")

        var overlayURL = findDir(rootEntries, named: "overlay")
        if overlayURL == nil,
           let bundledOverlay = Bundle.main.resourceURL?.appendingPathComponent("overlay"),
           isDirURL(bundledOverlay) {
            overlayURL = bundledOverlay
        }

        let translationsDir = findDir(rootEntries, named: "translations")
        let translationsEntries = translationsDir != nil ? childMap(translationsDir!) : [:]
        var jsons = translationsEntries
        if let sub = findDir(translationsEntries, named: "jsons") {
            for (k, v) in childMap(sub) { jsons[k] = v }
        }
        var scripts = translationsEntries
        if let sub = findDir(translationsEntries, named: "scripts") {
            for (k, v) in childMap(sub) { scripts[k] = v }
        }

        var baseJson: [String] = []
        var fullJson: [String] = []
        var incompleteJson: [String] = []
        var baseGpk: [String] = []
        var fullGpk: [String] = []
        var jsonFilesByLocale: [String: URL] = [:]

        for locale in supportedLocales {
            let baseJsonURL = findFile(jsons, named: "\(locale).json")
            let hasBaseJ = baseJsonURL != nil
            let hasLxhJ = findFile(jsons, named: "\(locale)-lxh.json") != nil
            if let baseJsonURL { jsonFilesByLocale[locale] = baseJsonURL }
            if hasBaseJ { baseJson.append(locale) }
            if hasBaseJ && hasLxhJ { fullJson.append(locale) }
            else if hasBaseJ || hasLxhJ { incompleteJson.append(locale) }

            let scriptName = gpkScriptFilename(for: locale)
            let hasBaseG = (scriptName == nil)
                ? (archives["script.gpk"] != nil)
                : isNonEmptyFile(scripts[scriptName!])
            let hasLxhG = isNonEmptyFile(scripts[gpkLxhFilename(for: locale)])
            if hasBaseG { baseGpk.append(locale) }
            if hasBaseG && hasLxhG { fullGpk.append(locale) }
        }

        let legacyZh = isNonEmptyFile(scripts["Script - chinese.GPK"]) &&
            !isNonEmptyFile(scripts["Script - chinese-compatible.GPK"])

        let bannerCandidates: [URL?] = [
            rootURL.appendingPathComponent("game-assets/launcher-art/SchoolDaysHQ-Launcher.png"),
            rootURL.appendingPathComponent("assets/SchoolDaysHQ-Launcher.png"),
            rootURL.appendingPathComponent("launcher-art/SchoolDaysHQ-Launcher.png"),
            Bundle.main.resourceURL?.appendingPathComponent("assets/SchoolDaysHQ-Launcher.png"),
        ]
        var banner: UIImage?
        for cand in bannerCandidates {
            if let url = cand, let img = UIImage(contentsOfFile: url.path) {
                banner = img
                break
            }
        }

        return SchoolDaysIOSFolderReport(
            rootURL: rootURL,
            missing: missing,
            baseJsonLanguages: baseJson,
            languages: fullJson,
            incompleteJsonLanguages: incompleteJson,
            baseGpkLanguages: baseGpk,
            gpkLanguages: fullGpk,
            selectedPacksDirectly: selectedDirectly,
            hasStylesAss: stylesURL != nil,
            hasForcedSubtitles: forcedSubtitlesURL != nil,
            hasOverlay: overlayURL != nil,
            retailPackCount: foundRetail,
            hasLxhPack: hasLxhPack,
            hasLegacyChineseGpk: legacyZh,
            routeURL: routeURL,
            stylesURL: stylesURL,
            forcedSubtitlesURL: forcedSubtitlesURL,
            overlayURL: overlayURL,
            jsonFilesByLocale: jsonFilesByLocale,
            bannerImage: banner
        )
    }
}

@MainActor
final class SchoolDaysIOSBookmarkManager: NSObject, UIDocumentPickerDelegate {
    private static let bookmarkKey = "me.hirameki.kotonoha.schooldays.ios.folderBookmark.v1"
    private nonisolated(unsafe) var activeScopedURL: URL?
    private var completion: ((URL?) -> Void)?

    deinit {
        activeScopedURL?.stopAccessingSecurityScopedResource()
    }

    func restoreBookmarkedFolder() -> URL? {
        guard let data = UserDefaults.standard.data(forKey: Self.bookmarkKey) else {
            return nil
        }
        var stale = false
        do {
            let url = try URL(
                resolvingBookmarkData: data,
                options: [],
                relativeTo: nil,
                bookmarkDataIsStale: &stale
            )
            if activeScopedURL != url {
                activeScopedURL?.stopAccessingSecurityScopedResource()
                if url.startAccessingSecurityScopedResource() {
                    activeScopedURL = url
                } else {
                    activeScopedURL = nil
                    UserDefaults.standard.removeObject(forKey: Self.bookmarkKey)
                    return nil
                }
            }
            if stale, let fresh = try? url.bookmarkData(options: [], includingResourceValuesForKeys: nil, relativeTo: nil) {
                UserDefaults.standard.set(fresh, forKey: Self.bookmarkKey)
            }
            return url
        } catch {
            UserDefaults.standard.removeObject(forKey: Self.bookmarkKey)
            return nil
        }
    }

    func forgetFolder() {
        activeScopedURL?.stopAccessingSecurityScopedResource()
        activeScopedURL = nil
        UserDefaults.standard.removeObject(forKey: Self.bookmarkKey)
    }

    func presentFolderPicker(from presenter: UIViewController, completion: @escaping (URL?) -> Void) {
        self.completion = completion
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.folder], asCopy: false)
        picker.allowsMultipleSelection = false
        picker.delegate = self
        presenter.present(picker, animated: true)
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let url = urls.first else {
            completion?(nil)
            completion = nil
            return
        }
        activeScopedURL?.stopAccessingSecurityScopedResource()
        if url.startAccessingSecurityScopedResource() {
            activeScopedURL = url
        } else {
            activeScopedURL = nil
        }
        if let bookmark = try? url.bookmarkData(options: [], includingResourceValuesForKeys: nil, relativeTo: nil) {
            UserDefaults.standard.set(bookmark, forKey: Self.bookmarkKey)
        }
        completion?(url)
        completion = nil
    }

    func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        completion?(nil)
        completion = nil
    }
}

// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
import Foundation
import Metal
#if canImport(MetalFX)
import MetalFX
#endif
import SwiftUI
import UIKit

@MainActor
final class SchoolDaysIOSLauncherState: ObservableObject {
    enum Tab: Int, CaseIterable, Identifiable {
        case display, graphics, audio, general, language, files
        var id: Int { rawValue }
    }

    private static let uiLangKey = "me.hirameki.kotonoha.schooldays.ios.uiLanguage.v1"
    private static let langSelectionKey = "me.hirameki.kotonoha.schooldays.ios.languageSelection.v1"
    private static let launcherMusicKey = "me.hirameki.kotonoha.schooldays.ios.launcherMusic.v1"

    let configStore = SchoolDaysIOSConfigStore()
    let bookmarks = SchoolDaysIOSBookmarkManager()

    @Published var uiLanguage: SchoolDaysUILanguage
    @Published var optionsOpen: Bool = false
    @Published var activeTab: Tab = .display
    @Published var statusMessage: String = ""
    @Published var statusIsError: Bool = false

    @Published var folder: SchoolDaysIOSFolderReport?
    @Published var savedLanguageSelection: String
    @Published var draftLanguageSelection: String
    @Published var savedConfig: SchoolDaysIOSConfigStore.Snapshot
    @Published var draftConfig: SchoolDaysIOSConfigStore.Snapshot
    @Published var discordLinked: Bool = SchoolDaysIOSDiscordIsLinked() != 0
    @Published var discordAuthBusy: Bool = false

    var discordSdkCompiled: Bool { SchoolDaysIOSDiscordSdkCompiled() != 0 }

    var onLaunch: ((
        String, String, String, String, String, String, String, Bool, Bool
    ) -> Void)?
    var onQuit: (() -> Void)?

    var strings: SchoolDaysStrings { SchoolDaysStrings(lang: uiLanguage) }

    var metalFXSupported: Bool {
        #if canImport(MetalFX) && !targetEnvironment(simulator)
        if #available(iOS 16.0, *), let device = MTLCreateSystemDefaultDevice() {
            return MTLFXSpatialScalerDescriptor.supportsDevice(device)
        }
        #endif
        return false
    }

    init() {
        let defaults = UserDefaults.standard
        if let savedTag = defaults.string(forKey: Self.uiLangKey),
           let parsed = SchoolDaysUILanguage.fromTag(savedTag) {
            self.uiLanguage = parsed
        } else {
            self.uiLanguage = SchoolDaysUILanguage.systemDefault()
        }
        let musicPref = defaults.object(forKey: Self.launcherMusicKey) == nil
            ? true : defaults.bool(forKey: Self.launcherMusicKey)
        let loaded = configStore.load(launcherMusicDefault: musicPref)
        self.savedConfig = loaded
        self.draftConfig = loaded
        let savedLang = defaults.string(forKey: Self.langSelectionKey) ?? "gpk:en"
        self.savedLanguageSelection = savedLang
        self.draftLanguageSelection = savedLang
        if self.savedConfig.upscaleBackend == SchoolDaysIOSConfigStore.upscaleMetalFX && !metalFXSupported {
            self.savedConfig.upscaleBackend = SchoolDaysIOSConfigStore.upscaleAuto
            self.draftConfig.upscaleBackend = SchoolDaysIOSConfigStore.upscaleAuto
        }
        bootstrap()
    }

    func bootstrap() {
        refreshFolder()
        if SchoolDaysIOSProvisioning.enabled {
            DispatchQueue.global(qos: .userInitiated).async {
                do {
                    try SchoolDaysIOSProvisioning.installMissingIfEnabled()
                    DispatchQueue.main.async {
                        self.refreshFolder()
                    }
                } catch {
                    DispatchQueue.main.async {
                        self.statusMessage = error.localizedDescription
                        self.statusIsError = true
                    }
                }
            }
        }
    }

    func setUILanguage(_ lang: SchoolDaysUILanguage) {
        uiLanguage = lang
        UserDefaults.standard.set(lang.rawValue, forKey: Self.uiLangKey)
        updateStatus()
    }

    func refreshFolder() {
        let candidateURL: URL?
        if let bookmarked = bookmarks.restoreBookmarkedFolder() {
            candidateURL = bookmarked
        } else {
            let defaultDir = SchoolDaysIOSProvisioning.defaultRootURL
            var isDir: ObjCBool = false
            if FileManager.default.fileExists(atPath: defaultDir.path, isDirectory: &isDir), isDir.boolValue {
                candidateURL = defaultDir
            } else {
                candidateURL = nil
            }
        }

        if let url = candidateURL {
            let report = SchoolDaysIOSFolderReport.inspect(rootURL: url)
            folder = report
            if !report.supportsSelection(savedLanguageSelection),
               let fallback = report.defaultSelection() {
                savedLanguageSelection = fallback
                draftLanguageSelection = fallback
                UserDefaults.standard.set(fallback, forKey: Self.langSelectionKey)
            }
        } else {
            folder = nil
        }
        updateStatus()
        syncLauncherBgm()
    }

    func syncLauncherBgm() {
        let rootPath = (folder != nil && folder!.retailPackCount >= 29) ? folder!.rootURL.path : ""
        SchoolDaysIOSUpdateLauncherBgm(rootPath, savedConfig.launcherMusic ? 1 : 0)
    }

    func pickFolder() {
        guard let presenter = Self.topViewController() else { return }
        bookmarks.presentFolderPicker(from: presenter) { [weak self] url in
            guard let self, url != nil else { return }
            self.refreshFolder()
        }
    }

    func disconnectFolder() {
        bookmarks.forgetFolder()
        refreshFolder()
    }

    func openOptions(tab: Tab = .display) {
        let musicPref = UserDefaults.standard.object(forKey: Self.launcherMusicKey) == nil
            ? true : UserDefaults.standard.bool(forKey: Self.launcherMusicKey)
        savedConfig = configStore.load(launcherMusicDefault: musicPref)
        draftConfig = savedConfig
        draftLanguageSelection = savedLanguageSelection
        activeTab = tab
        optionsOpen = true
    }

    func applyOptions() {
        do {
            let clearJson = SchoolDaysIOSFolderReport.isGpkSelection(draftLanguageSelection)
            try configStore.save(next: draftConfig, previous: savedConfig, clearTranslationPath: clearJson)
            savedConfig = draftConfig
            savedLanguageSelection = draftLanguageSelection
            UserDefaults.standard.set(savedLanguageSelection, forKey: Self.langSelectionKey)
            UserDefaults.standard.set(savedConfig.launcherMusic, forKey: Self.launcherMusicKey)
            syncLauncherBgm()
            optionsOpen = false
            statusMessage = strings.t("saved_ok")
            statusIsError = false
        } catch {
            statusMessage = error.localizedDescription
            statusIsError = true
        }
    }

    func cancelOptions() {
        draftConfig = savedConfig
        draftLanguageSelection = savedLanguageSelection
        optionsOpen = false
    }

    func resetDraftDefaults() {
        draftConfig = SchoolDaysIOSConfigStore.Snapshot()
        statusMessage = strings.t("reset_done")
        statusIsError = false
    }

    func toggleHomeMusic() {
        savedConfig.launcherMusic.toggle()
        draftConfig.launcherMusic = savedConfig.launcherMusic
        UserDefaults.standard.set(savedConfig.launcherMusic, forKey: Self.launcherMusicKey)
        syncLauncherBgm()
    }

    func linkDiscordAccount() {
        guard discordSdkCompiled, !discordAuthBusy else { return }
        discordAuthBusy = true
        let ctx = Unmanaged.passRetained(self).toOpaque()
        SchoolDaysIOSDiscordLinkAccount({ linked, message, userData in
            guard let userData else { return }
            let state = Unmanaged<SchoolDaysIOSLauncherState>.fromOpaque(userData).takeRetainedValue()
            let msgText = message.map { String(cString: $0) }
            Task { @MainActor in
                state.discordAuthBusy = false
                state.discordLinked = (linked != 0) || (SchoolDaysIOSDiscordIsLinked() != 0)
                if let msgText {
                    state.statusMessage = msgText
                    state.statusIsError = (linked == 0)
                }
            }
        }, ctx)
    }

    func unlinkDiscordAccount() {
        SchoolDaysIOSDiscordUnlinkAccount()
        discordLinked = false
        draftConfig.discordPresence = false
    }

    func wantsLxh(_ cfg: SchoolDaysIOSConfigStore.Snapshot) -> Bool {
        if let explicit = cfg.enableLxh { return explicit }
        return folder?.hasLxhPack ?? false
    }

    func effectiveLxh(_ cfg: SchoolDaysIOSConfigStore.Snapshot, selection: String) -> Bool {
        wantsLxh(cfg) && (folder?.supportsLxh(for: selection) ?? false)
    }

    func lxhStatusText(_ cfg: SchoolDaysIOSConfigStore.Snapshot, selection: String) -> String {
        if !wantsLxh(cfg) { return strings.t("lxh_off") }
        guard let folder, folder.hasLxhPack else { return strings.t("lxh_missing_pack") }
        if !folder.supportsLxh(for: selection) { return strings.t("lxh_missing_lang") }
        return strings.t("lxh_active")
    }

    func launchGame() {
        guard let folder else {
            openOptions(tab: .files)
            statusMessage = strings.t("missing")
            statusIsError = true
            return
        }
        guard folder.missing.isEmpty else {
            openOptions(tab: .files)
            statusMessage = folder.selectedPacksDirectly
                ? strings.t("selected_packs_directly")
                : "\(strings.t("status_missing")): \(folder.missing.prefix(5).joined(separator: ", "))"
            statusIsError = true
            return
        }
        guard folder.supportsSelection(savedLanguageSelection) else {
            openOptions(tab: .language)
            statusMessage = strings.t("missing")
            statusIsError = true
            return
        }
        let isGpk = SchoolDaysIOSFolderReport.isGpkSelection(savedLanguageSelection)
        let locale = SchoolDaysIOSFolderReport.selectionLocale(savedLanguageSelection)
        let transPath = isGpk ? "" : (folder.translationJsonURL(for: locale)?.path ?? "")
        let gpkLoc = isGpk ? locale : ""
        let lxh = effectiveLxh(savedConfig, selection: savedLanguageSelection)
        onLaunch?(
            folder.rootURL.path,
            folder.routeURL?.path ?? "",
            transPath,
            gpkLoc,
            folder.stylesURL?.path ?? "",
            folder.forcedSubtitlesURL?.path ?? "",
            folder.overlayURL?.path ?? "",
            lxh,
            folder.hasOverlay
        )
    }

    private func updateStatus() {
        guard let folder else {
            statusMessage = strings.t("missing")
            statusIsError = true
            return
        }
        if folder.selectedPacksDirectly {
            statusMessage = strings.t("selected_packs_directly")
            statusIsError = true
            return
        }
        if !folder.missing.isEmpty {
            statusMessage = "\(strings.t("status_missing")): \(folder.missing.prefix(4).joined(separator: ", "))"
            statusIsError = true
            return
        }
        statusMessage = "\(strings.t("ready")) · \(savedLanguageSelection) · \(lxhStatusText(savedConfig, selection: savedLanguageSelection))"
        statusIsError = false
    }

    static func topViewController() -> UIViewController? {
        let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
        let keyWindow = scenes.flatMap { $0.windows }.first { $0.isKeyWindow } ?? scenes.first?.windows.first
        var current = keyWindow?.rootViewController
        while let presented = current?.presentedViewController { current = presented }
        return current
    }
}

struct SchoolDaysIOSLauncherView: View {
    @ObservedObject var state: SchoolDaysIOSLauncherState

    private let brandBlue = Color(red: 0x18 / 255.0, green: 0x51 / 255.0, blue: 0x7E / 255.0)
    private let tabBg = Color(red: 0xDC / 255.0, green: 0xEB / 255.0, blue: 0xF2 / 255.0)
    private let brandInk = Color(red: 0x12 / 255.0, green: 0x34 / 255.0, blue: 0x54 / 255.0)

    var body: some View {
        ZStack {
            Color(UIColor.systemGroupedBackground).ignoresSafeArea()
            if state.optionsOpen {
                optionsScreen
            } else {
                homeScreen
            }
        }
        .preferredColorScheme(.light)
    }

    private var homeScreen: some View {
        ScrollView {
            VStack(spacing: 16) {
                headerArtwork
                Text("SCHOOL DAYS HQ · \(state.strings.t("title_launcher"))")
                    .font(.headline)
                    .foregroundColor(brandInk)

                statusBanner

                VStack(spacing: 12) {
                    Button(action: { state.launchGame() }) {
                        Text(state.strings.t("play"))
                            .font(.headline)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 14)
                    }
                    .buttonStyle(.borderedProminent)
                    .tint(brandBlue)

                    Button(action: { state.openOptions(tab: .display) }) {
                        Text(state.strings.t("options"))
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 10)
                    }
                    .buttonStyle(.bordered)

                    Button(action: {
                        state.openOptions(tab: .files)
                        state.pickFolder()
                    }) {
                        Text(state.strings.t("pick_folder"))
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 10)
                    }
                    .buttonStyle(.bordered)

                    Button(action: { state.toggleHomeMusic() }) {
                        Text(state.savedConfig.launcherMusic ? state.strings.t("music_on") : state.strings.t("music_off"))
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 8)
                    }
                    .buttonStyle(.bordered)

                    Menu {
                        ForEach(SchoolDaysUILanguage.allCases) { lang in
                            Button(lang.displayName) { state.setUILanguage(lang) }
                        }
                    } label: {
                        Text("\(state.strings.t("launcher_language")): \(state.uiLanguage.displayName)")
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 8)
                    }
                    .buttonStyle(.bordered)

                    Button(role: .destructive, action: { state.onQuit?() }) {
                        Text(state.strings.t("quit"))
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 8)
                    }
                    .buttonStyle(.bordered)
                }

                Text("Kotonoha v3 · School Days HQ v1.02 (iOS \(SchoolDaysIOSProvisioning.isDistributionBuild ? "DIST" : "DEV"))")
                    .font(.caption)
                    .foregroundColor(.secondary)
                    .padding(.top, 8)
            }
            .padding(20)
        }
    }

    @ViewBuilder
    private var headerArtwork: some View {
        let bundledBanner: UIImage? = {
            if let url = Bundle.main.resourceURL?.appendingPathComponent("assets/SchoolDaysHQ-Launcher.png") {
                return UIImage(contentsOfFile: url.path)
            }
            return nil
        }()
        if let image = state.folder?.bannerImage ?? bundledBanner {
            Image(uiImage: image)
                .resizable()
                .scaledToFit()
                .frame(maxHeight: 220)
                .clipShape(RoundedRectangle(cornerRadius: 12))
                .shadow(radius: 4)
        } else {
            RoundedRectangle(cornerRadius: 12)
                .fill(brandBlue)
                .frame(height: 120)
                .overlay(
                    Text("School Days HQ")
                        .font(.title2.bold())
                        .foregroundColor(.white)
                )
        }
    }

    private var statusBanner: some View {
        Text(state.statusMessage)
            .font(.footnote)
            .foregroundColor(state.statusIsError ? .red : brandInk)
            .multilineTextAlignment(.center)
            .frame(maxWidth: .infinity)
            .padding(10)
            .background(tabBg)
            .clipShape(RoundedRectangle(cornerRadius: 8))
    }

    private var optionsScreen: some View {
        VStack(spacing: 0) {
            Text(state.strings.t("title_options"))
                .font(.headline)
                .foregroundColor(brandInk)
                .padding(.top, 12)

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    tabButton(.display, state.strings.t("tab_display"))
                    tabButton(.graphics, state.strings.t("tab_graphics"))
                    tabButton(.audio, state.strings.t("tab_audio"))
                    tabButton(.general, state.strings.t("tab_general"))
                    tabButton(.language, state.strings.t("tab_language"))
                    tabButton(.files, state.strings.t("tab_files"))
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
            }

            Divider()

            Form {
                switch state.activeTab {
                case .display: displayTab
                case .graphics: graphicsTab
                case .audio: audioTab
                case .general: generalTab
                case .language: languageTab
                case .files: filesTab
                }
            }

            Divider()
            HStack(spacing: 12) {
                Button(state.strings.t("reset")) { state.resetDraftDefaults() }
                    .buttonStyle(.bordered)
                Spacer()
                Button(state.strings.t("cancel")) { state.cancelOptions() }
                    .buttonStyle(.bordered)
                Button(state.strings.t("apply")) { state.applyOptions() }
                    .buttonStyle(.borderedProminent)
                    .tint(brandBlue)
            }
            .padding(14)
        }
    }

    private func tabButton(_ tab: SchoolDaysIOSLauncherState.Tab, _ title: String) -> some View {
        let selected = state.activeTab == tab
        return Button(title) { state.activeTab = tab }
            .font(.subheadline.weight(.semibold))
            .padding(.horizontal, 14)
            .padding(.vertical, 8)
            .background(selected ? brandBlue : tabBg)
            .foregroundColor(selected ? .white : brandInk)
            .clipShape(Capsule())
    }

    @ViewBuilder
    private var displayTab: some View {
        Section {
            Text(state.strings.t("display_note"))
                .font(.footnote)
                .foregroundColor(.secondary)
            Toggle(state.strings.t("vsync"), isOn: $state.draftConfig.vsync)
            Picker(state.strings.t("narrative_aspect"), selection: $state.draftConfig.contentAspectPreference) {
                Text(state.strings.t("aspect_auto")).tag(0)
                Text(state.strings.t("aspect_43")).tag(1)
                Text(state.strings.t("aspect_169")).tag(2)
            }
            Picker(state.strings.t("frame_limit"), selection: $state.draftConfig.frameLimit) {
                Text(state.strings.t("fps_unlimited")).tag(0)
                Text("30 FPS").tag(30)
                Text("60 FPS").tag(60)
            }
        }
    }

    @ViewBuilder
    private var graphicsTab: some View {
        Section {
            Text(state.strings.t("renderer_metal"))
                .font(.subheadline)
                .foregroundColor(.secondary)
            VStack(alignment: .leading) {
                Text("\(state.strings.t("render_scale")): \(String(format: "%.2fx", state.draftConfig.renderScale))")
                Slider(value: $state.draftConfig.renderScale, in: 0.25...1.0, step: 0.05)
            }
            Picker(state.strings.t("upscaler"), selection: $state.draftConfig.upscaleBackend) {
                Text("Auto").tag(SchoolDaysIOSConfigStore.upscaleAuto)
                Text("None").tag(SchoolDaysIOSConfigStore.upscaleNone)
                Text("Linear").tag(SchoolDaysIOSConfigStore.upscaleLinear)
                if state.metalFXSupported {
                    Text("MetalFX").tag(SchoolDaysIOSConfigStore.upscaleMetalFX)
                }
            }
            .onChange(of: state.draftConfig.upscaleBackend) { newValue in
                if newValue == SchoolDaysIOSConfigStore.upscaleMetalFX {
                    if state.draftConfig.renderScale >= 1.0 {
                        state.draftConfig.renderScale = 0.75
                    }
                    if state.draftConfig.upscaleFactor <= 1.0 {
                        state.draftConfig.upscaleFactor = 1.5
                    }
                }
            }
            VStack(alignment: .leading) {
                Text("\(state.strings.t("upscale_factor")): \(String(format: "%.2fx", state.draftConfig.upscaleFactor))")
                Slider(value: $state.draftConfig.upscaleFactor, in: 1.0...4.0, step: 0.25)
            }
            Text(state.strings.t("upscale_off_note"))
                .font(.footnote)
                .foregroundColor(.secondary)
        }
    }

    @ViewBuilder
    private var audioTab: some View {
        Section(state.strings.t("audio_retail")) {
            Stepper("\(state.strings.t("bgm_vol")): \(state.draftConfig.bgmVolume) / 10",
                    value: $state.draftConfig.bgmVolume, in: 0...10)
            Stepper("\(state.strings.t("se_vol")): \(state.draftConfig.seVolume) / 10",
                    value: $state.draftConfig.seVolume, in: 0...10)
            Stepper("\(state.strings.t("voice_vol")): \(state.draftConfig.voiceVolume) / 10",
                    value: $state.draftConfig.voiceVolume, in: 0...10)
            Toggle(state.strings.t("men_voice"), isOn: $state.draftConfig.menVoice)
            Toggle(state.strings.t("mute_game"), isOn: $state.draftConfig.mute)
        }
        Section(state.strings.t("audio_engine")) {
            VStack(alignment: .leading) {
                Text("\(state.strings.t("master_vol")): \(Int((state.draftConfig.masterVolume * 100).rounded()))%")
                Slider(value: $state.draftConfig.masterVolume, in: 0...1, step: 0.05)
            }
            VStack(alignment: .leading) {
                Text("\(state.strings.t("movie_vol")): \(Int((state.draftConfig.movieVolume * 100).rounded()))%")
                Slider(value: $state.draftConfig.movieVolume, in: 0...1, step: 0.05)
            }
            Toggle(state.strings.t("launcher_music"), isOn: $state.draftConfig.launcherMusic)
        }
    }

    @ViewBuilder
    private var generalTab: some View {
        Section(state.strings.t("general_retail")) {
            Toggle(state.strings.t("text_view"), isOn: $state.draftConfig.textView)
            Toggle(state.strings.t("skip_unread"), isOn: $state.draftConfig.skip)
            Toggle(state.strings.t("super_skip"), isOn: $state.draftConfig.superSkip)
            Toggle(state.strings.t("auto_draw"), isOn: $state.draftConfig.autoDraw)
            Toggle(state.strings.t("auto_mode"), isOn: $state.draftConfig.autoMode)
        }
        Section(state.strings.t("general_engine")) {
            Toggle(state.strings.t("swap_ab"), isOn: $state.draftConfig.swapControllerAB)
            Toggle(state.strings.t("forced_subtitles"), isOn: $state.draftConfig.enableForcedSubtitles)
        }
        Section(state.strings.t("lxh_heading")) {
            Toggle(state.strings.t("enable_lxh"), isOn: Binding(
                get: { state.wantsLxh(state.draftConfig) },
                set: { state.draftConfig.enableLxh = $0 }
            ))
            Text(state.lxhStatusText(state.draftConfig, selection: state.draftLanguageSelection))
                .font(.footnote)
                .foregroundColor(.secondary)
        }
        Section(state.strings.t("discord_heading")) {
            Toggle(state.strings.t("discord_enable"), isOn: $state.draftConfig.discordPresence)
                .disabled(!state.discordSdkCompiled)
            if state.discordSdkCompiled {
                Text(state.discordLinked ? state.strings.t("discord_linked") : state.strings.t("discord_unlinked"))
                    .font(.footnote)
                    .foregroundColor(.secondary)
                if state.discordLinked {
                    Button(state.strings.t("discord_unlink"), role: .destructive) {
                        state.unlinkDiscordAccount()
                    }
                } else {
                    Button(state.strings.t("discord_link")) {
                        state.linkDiscordAccount()
                    }
                    .disabled(state.discordAuthBusy)
                }
            } else {
                Text(state.strings.t("discord_sdk_unavailable"))
                    .font(.footnote)
                    .foregroundColor(.secondary)
            }
            Text(state.strings.t("discord_note"))
                .font(.footnote)
                .foregroundColor(.secondary)
        }
    }

    @ViewBuilder
    private var languageTab: some View {
        Section(state.strings.t("lang_gpk_heading")) {
            ForEach(SchoolDaysIOSFolderReport.supportedLocales, id: \.self) { locale in
                let sel = SchoolDaysIOSFolderReport.formatSelection(backend: "gpk", locale: locale)
                let avail = state.folder?.baseGpkLanguages.contains(locale) ?? false
                Button(action: { if avail { state.draftLanguageSelection = sel } }) {
                    HStack {
                        Text("\(locale) (GPK)")
                        Spacer()
                        if state.draftLanguageSelection == sel {
                            Image(systemName: "checkmark")
                        } else if !avail {
                            Text(state.strings.t("status_missing"))
                                .font(.caption)
                                .foregroundColor(.secondary)
                        }
                    }
                }
                .disabled(!avail)
            }
        }
        Section(state.strings.t("lang_json_heading")) {
            ForEach(SchoolDaysIOSFolderReport.supportedLocales, id: \.self) { locale in
                let sel = SchoolDaysIOSFolderReport.formatSelection(backend: "json", locale: locale)
                let avail = state.folder?.baseJsonLanguages.contains(locale) ?? false
                Button(action: { if avail { state.draftLanguageSelection = sel } }) {
                    HStack {
                        Text("\(locale) (JSON)")
                        Spacer()
                        if state.draftLanguageSelection == sel {
                            Image(systemName: "checkmark")
                        } else if !avail {
                            Text(state.strings.t("status_missing"))
                                .font(.caption)
                                .foregroundColor(.secondary)
                        }
                    }
                }
                .disabled(!avail)
            }
            Text(state.strings.t("lang_note"))
                .font(.footnote)
                .foregroundColor(.secondary)
        }
    }

    @ViewBuilder
    private var filesTab: some View {
        Section {
            if let folder = state.folder {
                Text("\(state.strings.t("files_retail_packs")): \(folder.retailPackCount) / 29")
                Text("\(state.strings.t("files_lxh")): \(folder.hasLxhPack ? state.strings.t("status_ok") : state.strings.t("status_optional"))")
                Text("\(state.strings.t("files_route")): \(folder.routeURL != nil ? state.strings.t("status_ok") : state.strings.t("status_missing"))")
                Text("\(state.strings.t("files_styles")): \(folder.hasStylesAss ? state.strings.t("status_ok") : state.strings.t("status_optional"))")
                Text("\(state.strings.t("files_subtitles")): \(folder.hasForcedSubtitles ? state.strings.t("status_ok") : state.strings.t("status_optional"))")
                Text("\(state.strings.t("files_overlay")): \(folder.hasOverlay ? state.strings.t("status_ok") : state.strings.t("status_optional"))")
            } else {
                Text(state.strings.t("missing"))
                    .foregroundColor(.red)
            }
            Text(state.strings.t("ios_files_hint"))
                .font(.footnote)
                .foregroundColor(.secondary)
            Button(state.strings.t("pick_folder")) { state.pickFolder() }
            Button(state.strings.t("retry")) { state.refreshFolder() }
            Button(state.strings.t("forget"), role: .destructive) { state.disconnectFolder() }
        }
    }
}

private final class PortraitHostingController<Content: View>: UIHostingController<Content> {
    override var supportedInterfaceOrientations: UIInterfaceOrientationMask { .portrait }
    override var preferredInterfaceOrientationForPresentation: UIInterfaceOrientation { .portrait }
    override var shouldAutorotate: Bool { false }
}

@MainActor
@objc(SchoolDaysIOSLauncherPresenter)
public final class SchoolDaysIOSLauncherPresenter: NSObject {
    private static var hostWindow: UIWindow?
    private static var state: SchoolDaysIOSLauncherState?
    // Retain the active security-scoped bookmark manager across launcher dismissal
    // so gameplay keeps read access to user-authorized external folders.
    private static var activeBookmarks: SchoolDaysIOSBookmarkManager?

    @objc(presentWithOnLaunch:onQuit:)
    public static func present(
        onLaunch: @escaping (
            NSString, NSString, NSString, NSString, NSString, NSString, NSString, Bool, Bool
        ) -> Void,
        onQuit: @escaping () -> Void
    ) {
        let model = SchoolDaysIOSLauncherState()
        model.onLaunch = { dir, route, trans, gpk, styles, forced, overlay, lxh, hasOverlay in
            activeBookmarks = model.bookmarks
            onLaunch(
                dir as NSString,
                route as NSString,
                trans as NSString,
                gpk as NSString,
                styles as NSString,
                forced as NSString,
                overlay as NSString,
                lxh,
                hasOverlay
            )
        }
        model.onQuit = onQuit
        state = model

        let controller = PortraitHostingController(rootView: SchoolDaysIOSLauncherView(state: model))
        let window: UIWindow
        if let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene }).first {
            window = UIWindow(windowScene: scene)
        } else {
            window = UIWindow(frame: UIScreen.main.bounds)
        }
        window.rootViewController = controller
        window.windowLevel = .normal + 1
        window.makeKeyAndVisible()
        hostWindow = window
    }

    @objc
    public static func dismiss() {
        hostWindow?.isHidden = true
        hostWindow?.rootViewController = nil
        hostWindow = nil
        state = nil
    }
}

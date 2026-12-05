// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
import Foundation

enum SchoolDaysUILanguage: String, CaseIterable, Identifiable {
    case en = "en"
    case ptBR = "pt-BR"
    case es = "es"
    case ru = "ru"
    case zhCN = "zh-CN"

    var id: String { rawValue }

    var displayName: String {
        switch self {
        case .en: return "English"
        case .ptBR: return "Português (Brasil)"
        case .es: return "Español"
        case .ru: return "Русский"
        case .zhCN: return "简体中文"
        }
    }

    static func fromTag(_ tag: String?) -> SchoolDaysUILanguage? {
        guard let raw = tag?.trimmingCharacters(in: .whitespacesAndNewlines), !raw.isEmpty else {
            return nil
        }
        let folded = raw.replacingOccurrences(of: "_", with: "-").lowercased()
        if folded == "en" || folded.hasPrefix("en-") { return .en }
        if folded == "pt" || folded.hasPrefix("pt-") { return .ptBR }
        if folded == "es" || folded.hasPrefix("es-") { return .es }
        if folded == "ru" || folded.hasPrefix("ru-") { return .ru }
        if folded == "zh" || folded == "zh-cn" || folded.hasPrefix("zh-cn-") ||
            folded == "zh-hans" || folded.hasPrefix("zh-hans-") {
            return .zhCN
        }
        return nil
    }

    static func systemDefault() -> SchoolDaysUILanguage {
        for preferred in Locale.preferredLanguages {
            if let match = fromTag(preferred) { return match }
        }
        return .en
    }
}

struct SchoolDaysStrings {
    let lang: SchoolDaysUILanguage

    func t(_ key: String) -> String {
        switch lang {
        case .en: return Self.en[key] ?? key
        case .ptBR: return Self.ptBR[key] ?? Self.en[key] ?? key
        case .es: return Self.es[key] ?? Self.en[key] ?? key
        case .ru: return Self.ru[key] ?? Self.en[key] ?? key
        case .zhCN: return Self.zhCN[key] ?? Self.en[key] ?? key
        }
    }

    private static let en: [String: String] = [
        "title_launcher": "LAUNCHER",
        "title_options": "SETUP / OPTIONS",
        "play": "Play",
        "options": "Options",
        "quit": "Quit",
        "pick_folder": "Select SchoolDaysHQ folder",
        "retry": "Check again",
        "forget": "Disconnect folder",
        "apply": "Apply",
        "cancel": "Cancel",
        "reset": "Reset defaults",
        "tab_display": "Display",
        "tab_graphics": "Graphics",
        "tab_audio": "Audio",
        "tab_general": "General",
        "tab_language": "Language",
        "tab_files": "Game Files",
        "music_on": "Launcher music: ON",
        "music_off": "Launcher music: OFF",
        "launcher_language": "Launcher language",
        "missing": "School Days HQ could not start. Select the SchoolDaysHQ folder containing Packs, game-assets, overlay and translations.",
        "selected_packs_directly": "You selected the Packs folder directly. Select the parent SchoolDaysHQ folder so the launcher can also access game-assets, overlay and translations.",
        "ready": "Ready",
        "saved_ok": "Settings saved.",
        "reset_done": "Defaults staged. Tap Apply to save.",
        "display_note": "Gameplay launches in fullscreen landscape (FULL / 16:9). Narrative aspect and frame limit are shared via Kotonoha.ini; script and video timing stays at 24 fps.",
        "vsync": "VSync",
        "narrative_aspect": "Narrative aspect",
        "aspect_auto": "Automatic",
        "aspect_43": "4:3 (Standard)",
        "aspect_169": "16:9 (Wide)",
        "frame_limit": "Mobile frame limit",
        "fps_unlimited": "Unlimited (device Hz)",
        "renderer_metal": "Renderer: Metal (Apple native)",
        "render_scale": "Render scale",
        "upscaler": "Upscaler backend",
        "upscale_factor": "Upscale factor",
        "upscale_off_note": "At 1.00x upscaling is OFF. MetalFX requires iOS 16+ supported hardware and render scale below 1.00x; Auto falls back to Linear when unavailable.",
        "audio_retail": "Game audio (retail Config.DAT)",
        "bgm_vol": "BGM volume",
        "se_vol": "SE volume",
        "voice_vol": "Voice volume",
        "men_voice": "Male voices",
        "mute_game": "Mute game audio",
        "audio_engine": "Engine & Launcher audio",
        "master_vol": "Master volume",
        "movie_vol": "Movie volume",
        "launcher_music": "Launcher title music (launcher only)",
        "general_retail": "Gameplay options (retail Config.DAT)",
        "text_view": "Show text / subtitles",
        "skip_unread": "Skip unread scenes",
        "super_skip": "SuperSkip / jump to next choice",
        "auto_draw": "Auto draw",
        "auto_mode": "Auto mode",
        "general_engine": "Engine options (settings.json)",
        "swap_ab": "Swap controller A/B",
        "forced_subtitles": "Enable forced subtitles (.ass)",
        "lxh_heading": "Optional expansion (Kotonoha.ini)",
        "enable_lxh": "Enable L×H endings",
        "lxh_active": "L×H active (7 epilogues)",
        "lxh_off": "Base HQ (L×H off)",
        "lxh_missing_pack": "Base HQ (Packs/LxH.GPK not found)",
        "lxh_missing_lang": "Base HQ (L×H translation unavailable for this language)",
        "discord_heading": "Discord Rich Presence",
        "discord_enable": "Enable Discord Rich Presence",
        "discord_link": "Connect Discord account",
        "discord_unlink": "Disconnect Discord account",
        "discord_linked": "Status: Discord account linked",
        "discord_unlinked": "Status: Not linked (optional; not required to play)",
        "discord_sdk_unavailable": "Discord Social SDK for iOS is not bundled in this build.",
        "discord_note": "Optional. Displays only sanitized School Days HQ status (Application ID 1575710571171684434). On iOS, official Rich Presence requires OAuth2 + PKCE account linking; playing School Days never requires Discord login.",
        "lang_gpk_heading": "Native GPK packs (translations/scripts/)",
        "lang_json_heading": "JSON dictionaries (translations/jsons/)",
        "lang_note": "Base HQ translations work independently of L×H. When L×H is enabled, matching L×H files are required without silent language fallback.",
        "files_retail_packs": "Retail packs",
        "files_lxh": "Optional LxH.GPK",
        "files_route": "Route (ktnroute)",
        "files_styles": "styles.ass",
        "files_subtitles": "forced_subtitles/",
        "files_overlay": "overlay/",
        "status_ok": "OK",
        "status_missing": "Missing",
        "status_optional": "Not present (optional)",
        "ios_files_hint": "You can also copy Packs into Files app -> On My iPhone/iPad -> School Days HQ -> SchoolDaysHQ."
    ]

    private static let ptBR: [String: String] = [
        "title_launcher": "LAUNCHER",
        "title_options": "OPÇÕES / CONFIGURAÇÃO",
        "play": "Jogar",
        "options": "Opções",
        "quit": "Sair",
        "pick_folder": "Selecionar pasta SchoolDaysHQ",
        "retry": "Verificar novamente",
        "forget": "Desconectar pasta",
        "apply": "Aplicar",
        "cancel": "Cancelar",
        "reset": "Restaurar padrões",
        "tab_display": "Tela",
        "tab_graphics": "Gráficos",
        "tab_audio": "Áudio",
        "tab_general": "Geral",
        "tab_language": "Idioma",
        "tab_files": "Arquivos",
        "music_on": "Música do launcher: LIGADA",
        "music_off": "Música do launcher: DESLIGADA",
        "launcher_language": "Idioma do launcher",
        "missing": "School Days HQ não pôde iniciar. Selecione a pasta SchoolDaysHQ contendo Packs, game-assets, overlay e translations.",
        "selected_packs_directly": "Você selecionou a pasta Packs diretamente. Selecione a pasta pai SchoolDaysHQ para acessar também game-assets, overlay e translations.",
        "ready": "Pronto",
        "saved_ok": "Configurações salvas.",
        "reset_done": "Padrões preparados. Toque em Aplicar para salvar.",
        "display_note": "O jogo inicia em tela cheia paisagem (FULL / 16:9). O aspecto narrativo e o limite de quadros são salvos em Kotonoha.ini; script e vídeo permanecem em 24 fps.",
        "vsync": "VSync",
        "narrative_aspect": "Aspecto narrativo",
        "aspect_auto": "Automático",
        "frame_limit": "Limite de FPS mobile",
        "fps_unlimited": "Ilimitado (Hz do aparelho)",
        "renderer_metal": "Renderizador: Metal (nativo Apple)",
        "render_scale": "Escala de renderização",
        "upscaler": "Upscaler",
        "upscale_factor": "Fator de upscale",
        "upscale_off_note": "Em 1.00x o upscaling fica desligado. MetalFX requer iOS 16+ compatível e escala abaixo de 1.00x; Auto usa Linear se indisponível.",
        "audio_retail": "Áudio do jogo (Config.DAT original)",
        "bgm_vol": "Volume BGM",
        "se_vol": "Volume SE",
        "voice_vol": "Volume Voz",
        "men_voice": "Vozes masculinas",
        "mute_game": "Silenciar áudio do jogo",
        "audio_engine": "Áudio da engine e launcher",
        "master_vol": "Volume geral",
        "movie_vol": "Volume de vídeos",
        "launcher_music": "Música tema do launcher",
        "general_retail": "Opções de jogo (Config.DAT original)",
        "text_view": "Exibir texto / legendas",
        "skip_unread": "Pular cenas não lidas",
        "super_skip": "SuperSkip / avançar até próxima escolha",
        "auto_draw": "Auto draw",
        "auto_mode": "Modo automático",
        "general_engine": "Opções da engine (settings.json)",
        "swap_ab": "Inverter A/B do controle",
        "forced_subtitles": "Ativar legendas forçadas (.ass)",
        "lxh_heading": "Expansão opcional (Kotonoha.ini)",
        "enable_lxh": "Ativar finais L×H",
        "lxh_active": "L×H ativo (7 epílogos)",
        "lxh_off": "HQ base (L×H desativado)",
        "lxh_missing_pack": "HQ base (Packs/LxH.GPK ausente)",
        "lxh_missing_lang": "HQ base (tradução L×H indisponível neste idioma)",
        "discord_heading": "Discord Rich Presence",
        "discord_enable": "Ativar Discord Rich Presence",
        "discord_link": "Conectar conta do Discord",
        "discord_unlink": "Desconectar conta do Discord",
        "discord_linked": "Status: Conta do Discord conectada",
        "discord_unlinked": "Status: Não conectada (opcional; não é necessária para jogar)",
        "discord_sdk_unavailable": "Discord Social SDK para iOS não está incluído nesta build.",
        "discord_note": "Opcional. Exibe apenas status higienizado de School Days HQ. No iOS, o Rich Presence oficial exige vinculação OAuth2 + PKCE; jogar School Days nunca exige login no Discord.",
        "lang_gpk_heading": "Pacotes GPK nativos (translations/scripts/)",
        "lang_json_heading": "Dicionários JSON (translations/jsons/)",
        "lang_note": "As traduções HQ funcionam independentemente do L×H. Com L×H ativado, os arquivos L×H correspondentes são obrigatórios.",
        "files_retail_packs": "Pacotes originais",
        "files_lxh": "LxH.GPK opcional",
        "files_route": "Rota (ktnroute)",
        "status_missing": "Ausente",
        "status_optional": "Não presente (opcional)",
        "ios_files_hint": "Você também pode copiar Packs no app Arquivos -> No Meu iPhone/iPad -> School Days HQ -> SchoolDaysHQ."
    ]

    private static let es: [String: String] = [
        "title_options": "OPCIONES",
        "play": "Jugar",
        "options": "Opciones",
        "quit": "Salir",
        "pick_folder": "Seleccionar carpeta SchoolDaysHQ",
        "retry": "Comprobar de nuevo",
        "forget": "Desconectar carpeta",
        "apply": "Aplicar",
        "cancel": "Cancelar",
        "reset": "Restablecer",
        "tab_display": "Pantalla",
        "tab_graphics": "Gráficos",
        "tab_audio": "Audio",
        "tab_general": "General",
        "tab_language": "Idioma",
        "tab_files": "Archivos",
        "music_on": "Música del launcher: SÍ",
        "music_off": "Música del launcher: NO",
        "launcher_language": "Idioma del launcher",
        "ready": "Listo",
        "saved_ok": "Configuración guardada.",
        "discord_heading": "Discord Rich Presence",
        "discord_enable": "Activar Discord Rich Presence",
        "discord_link": "Conectar cuenta de Discord",
        "discord_unlink": "Desconectar cuenta de Discord",
        "discord_linked": "Estado: Cuenta de Discord vinculada",
        "discord_unlinked": "Estado: No vinculada (opcional)",
        "discord_sdk_unavailable": "Discord Social SDK para iOS no está incluido en esta compilación.",
        "status_missing": "Falta"
    ]

    private static let ru: [String: String] = [
        "title_options": "НАСТРОЙКИ",
        "play": "Играть",
        "options": "Настройки",
        "quit": "Выход",
        "pick_folder": "Выбрать папку SchoolDaysHQ",
        "retry": "Проверить снова",
        "forget": "Отключить папку",
        "apply": "Применить",
        "cancel": "Отмена",
        "reset": "Сбросить",
        "tab_display": "Экран",
        "tab_graphics": "Графика",
        "tab_audio": "Аудио",
        "tab_general": "Общие",
        "tab_language": "Язык",
        "tab_files": "Файлы",
        "music_on": "Музыка лаунчера: ВКЛ",
        "music_off": "Музыка лаунчера: ВЫКЛ",
        "launcher_language": "Язык лаунчера",
        "ready": "Готово",
        "saved_ok": "Настройки сохранены.",
        "discord_heading": "Discord Rich Presence",
        "discord_enable": "Включить Discord Rich Presence",
        "discord_link": "Подключить аккаунт Discord",
        "discord_unlink": "Отключить аккаунт Discord",
        "discord_linked": "Статус: Аккаунт Discord подключён",
        "discord_unlinked": "Статус: Не подключён (необязательно)",
        "discord_sdk_unavailable": "Discord Social SDK для iOS не включён в эту сборку.",
        "status_missing": "Отсутствует"
    ]

    private static let zhCN: [String: String] = [
        "title_options": "设置 / 选项",
        "play": "开始游戏",
        "options": "选项",
        "quit": "退出",
        "pick_folder": "选择 SchoolDaysHQ 文件夹",
        "retry": "重新检查",
        "forget": "断开文件夹",
        "apply": "应用",
        "cancel": "取消",
        "reset": "恢复默认",
        "tab_display": "显示",
        "tab_graphics": "图形",
        "tab_audio": "音频",
        "tab_general": "常规",
        "tab_language": "语言",
        "tab_files": "游戏文件",
        "music_on": "启动器音乐：开",
        "music_off": "启动器音乐：关",
        "launcher_language": "启动器语言",
        "ready": "就绪",
        "saved_ok": "设置已保存。",
        "discord_heading": "Discord Rich Presence",
        "discord_enable": "启用 Discord Rich Presence",
        "discord_link": "关联 Discord 账号",
        "discord_unlink": "取消关联 Discord 账号",
        "discord_linked": "状态：已关联 Discord 账号",
        "discord_unlinked": "状态：未关联（可选，不影响游戏）",
        "discord_sdk_unavailable": "此构建未包含适用于 iOS 的 Discord Social SDK。",
        "status_missing": "缺失"
    ]
}

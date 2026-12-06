#include <CrossDays/CrossDaysUiCatalog.hpp>

#include <algorithm>

namespace CrossDays {

CrossDaysUiCatalog::CrossDaysUiCatalog() {
  auto &en = tables_["en"];
  en["ui.app.banner"] = "Cross Days — Native English UI Prototype (A4-M3B)";
  en["ui.title.heading"] = "CROSS DAYS";
  en["ui.title.subtitle"] = "Native Integrated English UI Prototype (21 Retail Packs)";
  en["ui.title.new_game"] = "New Game (Scene Prototype)";
  en["ui.title.load"] = "Load [Mock — Persistence Pending]";
  en["ui.title.replay"] = "Replay [Mock — KTRF/GlobalFlag Pending]";
  en["ui.title.options"] = "Options";
  en["ui.title.exit"] = "Exit";

  en["ui.options.heading"] = "OPTIONS";
  en["ui.options.bgm_volume"] = "BGM Volume";
  en["ui.options.se_volume"] = "SE Volume";
  en["ui.options.voice_volume"] = "Voice Volume";
  en["ui.options.master_mute"] = "Mute Audio";
  en["ui.options.men_voice"] = "Male Voices";
  en["ui.options.text_view"] = "Subtitles (ASS/libass)";
  en["ui.options.skip_mode"] = "Skip Read Only";
  en["ui.options.display_aspect"] = "Widescreen (16:9)";
  en["ui.options.display_entry"] = "DISPLAY OPTIONS";
  en["ui.options.on"] = "ON";
  en["ui.options.off"] = "OFF";
  en["ui.options.back"] = "Back";

  en["ui.display.title"] = "DISPLAY OPTIONS";
  en["ui.display.breadcrumb"] = "OPTIONS > DISPLAY";
  en["ui.display.resolution"] = "RESOLUTION / REFRESH RATE";
  en["ui.display.resizable"] = "RESIZABLE";
  en["ui.display.vsync"] = "VSYNC";
  en["ui.display.upscaler"] = "UPSCALER";
  en["ui.display.shader_preset"] = "SHADER PRESET";
  en["ui.display.upscale_factor"] = "UPSCALE FACTOR";
  en["ui.display.default"] = "DEFAULT";
  en["ui.display.apply"] = "APPLY";
  en["ui.display.select_resolution"] = "SELECT RESOLUTION / REFRESH RATE";
  en["ui.display.select_upscaler"] = "SELECT UPSCALER";
  en["ui.display.select_shader_preset"] = "SELECT SHADER PRESET";
  en["ui.display.previous"] = "PREV";
  en["ui.display.next"] = "NEXT";
  en["ui.display.unavailable"] = "(UNAVAILABLE)";
  en["ui.display.status.applied"] = "DISPLAY SETTINGS APPLIED";
  en["ui.display.status.failed"] = "COULD NOT APPLY DISPLAY SETTINGS";
  en["ui.display.status.no_modes"] = "NO DISPLAY MODES AVAILABLE";
  en["ui.display.status.display_unavailable"] = "SELECTED DISPLAY IS NO LONGER AVAILABLE";
  en["ui.display.status.mode_unavailable"] = "SELECTED RESOLUTION / REFRESH RATE IS NO LONGER AVAILABLE";
  en["ui.display.status.shader_requires_mpv"] =
      "SHADER PRESETS REQUIRE MPV / OPENGL";
  en["ui.display.status.pending"] = "UNAPPLIED CHANGES — PRESS APPLY";
  en["ui.display.status.defaults_pending"] =
      "DEFAULT SETTINGS READY — PRESS APPLY";
  en["ui.display.status.no_changes"] = "NO DISPLAY CHANGES TO APPLY";
  en["ui.display.status.reverted"] = "DISPLAY SETTINGS REVERTED";
  en["ui.display.status.kept"] = "DISPLAY SETTINGS KEPT";
  en["ui.display.status.refresh_desktop"] =
      "WINDOWED MODE: REFRESH RATE IS CONTROLLED BY WINDOWS";
  en["ui.display.status.confirm_remaining"] = "KEEP OR REVERT WITHIN";
  en["ui.display.status.upscaler_unavailable"] =
      "UPSCALING IS NOT AVAILABLE IN THIS BUILD";
  en["ui.display.confirm_title"] = "KEEP THESE DISPLAY SETTINGS?";
  en["ui.display.confirm_keep"] = "KEEP";
  en["ui.display.confirm_revert"] = "REVERT";

  en["ui.exit.heading"] = "EXIT GAME";
  en["ui.exit.prompt"] = "Are you sure you want to exit Cross Days?";
  en["ui.exit.yes"] = "Yes";
  en["ui.exit.no"] = "No";

  en["ui.menubar.save"] = "Save [Mock]";
  en["ui.menubar.load"] = "Load [Mock]";
  en["ui.menubar.backlog"] = "BackLog [Mock]";
  en["ui.menubar.routemap"] = "RouteMap [Mock]";
  en["ui.menubar.options"] = "Options";
  en["ui.menubar.subtitles"] = "Subtitles";
  en["ui.menubar.title"] = "Title";
  en["ui.menubar.exit"] = "Exit";

  en["ui.mock.notice"] =
      "Mock placeholder: requires R5/R6 KTRF routing and isolated persistence.";

  // Architectural hooks for future es / pt-BR UI localization (REQ-001).
  auto &pt = tables_["pt-BR"];
  pt["ui.title.new_game"] = "Novo Jogo (Protótipo de Cena)";
  pt["ui.title.load"] = "Carregar [Mock]";
  pt["ui.title.replay"] = "Replay [Mock]";
  pt["ui.title.options"] = "Opções";
  pt["ui.title.exit"] = "Sair";
  pt["ui.options.heading"] = "OPÇÕES";
  pt["ui.options.back"] = "Voltar";
  pt["ui.options.display_entry"] = "OPÇÕES DE EXIBIÇÃO";
  pt["ui.display.title"] = "OPÇÕES DE EXIBIÇÃO";
  pt["ui.display.breadcrumb"] = "OPÇÕES > EXIBIÇÃO";
  pt["ui.display.resolution"] = "RESOLUÇÃO / TAXA DE ATUALIZAÇÃO";
  pt["ui.display.resizable"] = "REDIMENSIONÁVEL";
  pt["ui.display.vsync"] = "VSYNC";
  pt["ui.display.upscaler"] = "UPSCALER";
  pt["ui.display.shader_preset"] = "PRESET DE SHADER";
  pt["ui.display.upscale_factor"] = "FATOR DE AMPLIAÇÃO";
  pt["ui.display.default"] = "PADRÃO";
  pt["ui.display.apply"] = "APLICAR";
  pt["ui.display.select_resolution"] = "SELECIONAR RESOLUÇÃO";
  pt["ui.display.select_upscaler"] = "SELECIONAR UPSCALER";
  pt["ui.display.select_shader_preset"] = "SELECIONAR PRESET DE SHADER";
  pt["ui.display.previous"] = "ANTERIOR";
  pt["ui.display.next"] = "PRÓXIMO";
  pt["ui.display.unavailable"] = "(INDISPONÍVEL)";
  pt["ui.display.status.applied"] = "CONFIGURAÇÕES DE EXIBIÇÃO APLICADAS";
  pt["ui.display.status.failed"] = "NÃO FOI POSSÍVEL APLICAR AS CONFIGURAÇÕES";
  pt["ui.display.status.no_modes"] = "NENHUMA RESOLUÇÃO DISPONÍVEL";
  pt["ui.display.status.display_unavailable"] = "A TELA SELECIONADA NÃO ESTÁ MAIS DISPONÍVEL";
  pt["ui.display.status.mode_unavailable"] = "A RESOLUÇÃO / TAXA DE ATUALIZAÇÃO SELECIONADA NÃO ESTÁ MAIS DISPONÍVEL";
  pt["ui.display.status.shader_requires_mpv"] =
      "PRESETS DE SHADER EXIGEM MPV / OPENGL";
  pt["ui.display.status.pending"] = "ALTERAÇÕES PENDENTES — PRESSIONE APLICAR";
  pt["ui.display.status.defaults_pending"] =
      "PADRÕES CARREGADOS — PRESSIONE APLICAR";
  pt["ui.display.status.no_changes"] = "NENHUMA ALTERAÇÃO PARA APLICAR";
  pt["ui.display.status.reverted"] = "CONFIGURAÇÕES DE EXIBIÇÃO REVERTIDAS";
  pt["ui.display.status.kept"] = "CONFIGURAÇÕES DE EXIBIÇÃO MANTIDAS";
  pt["ui.display.status.refresh_desktop"] =
      "MODO JANELA: A TAXA DE ATUALIZAÇÃO É CONTROLADA PELO WINDOWS";
  pt["ui.display.status.confirm_remaining"] = "MANTER OU REVERTER EM";
  pt["ui.display.status.upscaler_unavailable"] =
      "UPSCALE NÃO ESTÁ DISPONÍVEL NESTA BUILD";
  pt["ui.display.confirm_title"] = "MANTER ESTAS CONFIGURAÇÕES?";
  pt["ui.display.confirm_keep"] = "MANTER";
  pt["ui.display.confirm_revert"] = "REVERTER";
  pt["ui.exit.prompt"] = "Deseja realmente sair do Cross Days?";
  pt["ui.exit.yes"] = "Sim";
  pt["ui.exit.no"] = "Não";

  auto &es = tables_["es"];
  es["ui.title.new_game"] = "Nueva Partida (Prototipo de Escena)";
  es["ui.title.load"] = "Cargar [Mock]";
  es["ui.title.replay"] = "Repetición [Mock]";
  es["ui.title.options"] = "Opciones";
  es["ui.title.exit"] = "Salir";
  es["ui.options.heading"] = "OPCIONES";
  es["ui.options.back"] = "Volver";
  es["ui.exit.prompt"] = "¿Seguro que deseas salir de Cross Days?";
  es["ui.exit.yes"] = "Sí";
  es["ui.exit.no"] = "No";

  es["ui.options.display_entry"] = "OPCIONES DE PANTALLA";
  es["ui.display.title"] = "OPCIONES DE PANTALLA";
  es["ui.display.breadcrumb"] = "OPCIONES > PANTALLA";
  es["ui.display.resolution"] = "RESOLUCIÓN / FRECUENCIA";
  es["ui.display.resizable"] = "REDIMENSIONABLE";
  es["ui.display.vsync"] = "VSYNC";
  es["ui.display.upscaler"] = "UPSCALER";
  es["ui.display.shader_preset"] = "PREAJUSTE DE SHADER";
  es["ui.display.upscale_factor"] = "FACTOR DE ESCALADO";
  es["ui.display.default"] = "PREDETERMINADO";
  es["ui.display.apply"] = "APLICAR";
  es["ui.display.select_resolution"] = "SELECCIONAR RESOLUCIÓN";
  es["ui.display.select_upscaler"] = "SELECCIONAR UPSCALER";
  es["ui.display.select_shader_preset"] = "SELECCIONAR PREAJUSTE";
  es["ui.display.previous"] = "ANTERIOR";
  es["ui.display.next"] = "SIGUIENTE";
  es["ui.display.unavailable"] = "(NO DISPONIBLE)";
  es["ui.display.status.applied"] = "CONFIGURACIÓN DE PANTALLA APLICADA";
  es["ui.display.status.failed"] = "NO SE PUDO APLICAR LA CONFIGURACIÓN";
  es["ui.display.status.no_modes"] = "NO HAY RESOLUCIONES DISPONIBLES";
  es["ui.display.status.display_unavailable"] = "LA PANTALLA SELECCIONADA YA NO ESTÁ DISPONIBLE";
  es["ui.display.status.mode_unavailable"] = "LA RESOLUCIÓN / FRECUENCIA SELECCIONADA YA NO ESTÁ DISPONIBLE";
  es["ui.display.status.shader_requires_mpv"] =
      "LOS PREAJUSTES REQUIEREN MPV / OPENGL";
  es["ui.display.status.pending"] = "CAMBIOS PENDIENTES — PULSA APLICAR";
  es["ui.display.status.defaults_pending"] =
      "VALORES PREDETERMINADOS LISTOS — PULSA APLICAR";
  es["ui.display.status.no_changes"] = "NO HAY CAMBIOS PARA APLICAR";
  es["ui.display.status.reverted"] = "CONFIGURACIÓN DE PANTALLA REVERTIDA";
  es["ui.display.status.kept"] = "CONFIGURACIÓN DE PANTALLA CONSERVADA";
  es["ui.display.status.refresh_desktop"] =
      "MODO VENTANA: WINDOWS CONTROLA LA FRECUENCIA DE ACTUALIZACIÓN";
  es["ui.display.status.confirm_remaining"] = "CONFIRMA EN";
  es["ui.display.status.upscaler_unavailable"] =
      "EL ESCALADO NO ESTÁ DISPONIBLE EN ESTA COMPILACIÓN";
  es["ui.display.confirm_title"] = "¿MANTENER ESTA CONFIGURACIÓN?";
  es["ui.display.confirm_keep"] = "MANTENER";
  es["ui.display.confirm_revert"] = "REVERTIR";

  auto &ja = tables_["ja"];
  ja["ui.options.display_entry"] = "画面設定";
  ja["ui.display.title"] = "画面設定";
  ja["ui.display.breadcrumb"] = "オプション > 画面";
  ja["ui.display.resolution"] = "解像度 / リフレッシュレート";
  ja["ui.display.resizable"] = "ウィンドウサイズ変更";
  ja["ui.display.vsync"] = "垂直同期";
  ja["ui.display.upscaler"] = "アップスケーラー";
  ja["ui.display.shader_preset"] = "シェーダープリセット";
  ja["ui.display.upscale_factor"] = "拡大率";
  ja["ui.display.default"] = "初期設定";
  ja["ui.display.apply"] = "適用";
  ja["ui.display.select_resolution"] = "解像度を選択";
  ja["ui.display.select_upscaler"] = "アップスケーラーを選択";
  ja["ui.display.select_shader_preset"] = "シェーダープリセットを選択";
  ja["ui.display.previous"] = "前へ";
  ja["ui.display.next"] = "次へ";
  ja["ui.display.unavailable"] = "（利用不可）";
  ja["ui.display.status.applied"] = "画面設定を適用しました";
  ja["ui.display.status.failed"] = "画面設定を適用できませんでした";
  ja["ui.display.status.no_modes"] = "利用可能な解像度がありません";
  ja["ui.display.status.display_unavailable"] = "選択したディスプレイは利用できなくなりました";
  ja["ui.display.status.mode_unavailable"] = "選択した解像度／リフレッシュレートは利用できなくなりました";
  ja["ui.display.status.shader_requires_mpv"] =
      "シェーダープリセットには MPV / OpenGL が必要です";
  ja["ui.display.status.pending"] = "未適用の変更 — 適用を押してください";
  ja["ui.display.status.defaults_pending"] =
      "初期設定を読み込みました — 適用を押してください";
  ja["ui.display.status.no_changes"] = "適用する変更はありません";
  ja["ui.display.status.reverted"] = "画面設定を元に戻しました";
  ja["ui.display.status.kept"] = "画面設定を保持しました";
  ja["ui.display.status.refresh_desktop"] =
      "ウィンドウモードでは Windows がリフレッシュレートを管理します";
  ja["ui.display.status.confirm_remaining"] = "残り時間";
  ja["ui.display.status.upscaler_unavailable"] =
      "このビルドではアップスケーリングを利用できません";
  ja["ui.display.confirm_title"] = "この画面設定を保持しますか？";
  ja["ui.display.confirm_keep"] = "保持";
  ja["ui.display.confirm_revert"] = "元に戻す";
}

void CrossDaysUiCatalog::SetLocale(std::string localeCode) {
  if (localeCode.empty())
    locale_ = "en";
  else
    locale_ = std::move(localeCode);
}

std::string CrossDaysUiCatalog::Text(std::string_view key) const {
  const std::string k(key);
  if (const auto lit = tables_.find(locale_); lit != tables_.end()) {
    if (const auto kit = lit->second.find(k); kit != lit->second.end())
      return kit->second;
  }
  const auto &en = tables_.at("en");
  if (const auto kit = en.find(k); kit != en.end())
    return kit->second;
  return k;
}

bool CrossDaysUiCatalog::HasKey(std::string_view key) const {
  const auto &en = tables_.at("en");
  return en.find(std::string(key)) != en.end();
}

std::vector<std::string> CrossDaysUiCatalog::SupportedLocales() const {
  std::vector<std::string> out;
  out.reserve(tables_.size());
  for (const auto &[k, _] : tables_)
    out.push_back(k);
  std::sort(out.begin(), out.end());
  return out;
}

} // namespace CrossDays

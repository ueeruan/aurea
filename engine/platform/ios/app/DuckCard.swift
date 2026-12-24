import SwiftUI

/// Os ajustes de "Abaixar com a voz", guardados enquanto o app está aberto.
@MainActor final class DuckSettings: ObservableObject {
    static let shared = DuckSettings()
    @Published var voice: Int64?
    @Published var amount: Float = 12
    @Published var sensitivity: Float = 50
    @Published var down: Float = 0.2
    @Published var up: Float = 0.5
}

/// A música (`music`) fica mais baixa enquanto outra camada (a voz) fala. O motor
/// (`Engine::duck_audio`) acha as falas e grava keyframes de Volume num desfazer só;
/// aplicar de novo com outros números parte do volume de antes. Par do Android: DuckCard.kt.
struct DuckCard: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var settings = DuckSettings.shared
    let music: Int64
    let tag: String
    @State private var row = ""

    private var voices: [LayerItem] {
        model.editingLayers.filter { $0.id != music && ($0.kind == 1 || $0.kind == 3) && layerAudioEnabled(model.layerPanelBits($0.id)) }
    }
    private var locked: Bool { model.editingLayers.first { $0.id == music }?.locked == true }

    var body: some View {
        let options = voices
        let chosen = options.firstIndex { $0.id == settings.voice } ?? 0
        AmCard(AureaText.t("duck_title"), id: tag + ".card") {
            if options.isEmpty {
                note("duck_need_voice")
            } else {
                note("duck_hint")
                AmChoiceRow(label: AureaText.t("duck_voice"), options: options.map(\.name), selected: chosen, tag: tag + ".voice") { i in
                    if options.indices.contains(i) { settings.voice = options[i].id }
                }
                ruler("amount", "duck_amount", $settings.amount, step: 0.1, max: 40, unit: "dB", decimals: 0, standard: 12)
                ruler("sensitivity", "duck_sensitivity", $settings.sensitivity, step: 0.4, max: 100, unit: "%", decimals: 0, standard: 50)
                ruler("down", "duck_down", $settings.down, step: 0.01, max: 2, unit: "s", decimals: 2, standard: 0.2)
                ruler("up", "duck_up", $settings.up, step: 0.01, max: 3, unit: "s", decimals: 2, standard: 0.5)
                AmNavRow(glyph: CupertinoGlyph.Mic, label: AureaText.t("duck_apply"), tag: tag + ".apply",
                         enabled: !model.importingMedia && !locked, chevron: false) {
                    model.duckAudio(music: music, voice: options[chosen].id, amountDb: settings.amount,
                                    sensitivity: settings.sensitivity, down: settings.down, up: settings.up)
                }
            }
        }
        .amParams(true)
        .accessibilityIdentifier(tag)
    }

    private func note(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, AmMetrics.inset).padding(.vertical, 6)
    }

    private func ruler(_ id: String, _ key: String, _ value: Binding<Float>, step: Float, max: Float, unit: String,
                       decimals: Int, standard: Float) -> some View {
        let label = AureaText.t(key)
        return AmRuler(label: label, value: value.wrappedValue, step: step, range: 0...max,
                       text: comUnidade(numeroPtBr(value.wrappedValue, casas: decimals), unit), reset: standard,
                       selected: row == id, identifier: "\(tag).\(id)",
                       onSelect: { row = id }, onBegin: {}, onValue: { value.wrappedValue = $0 }, onEnd: {},
                       onKeypad: {
                           model.numericKeypad = KeypadRequest(title: label, value: value.wrappedValue, unit: unit, min: 0, max: max,
                                                               decimals: decimals) { value.wrappedValue = $0 }
                       },
                       onReset: { value.wrappedValue = standard })
    }
}

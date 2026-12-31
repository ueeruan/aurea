// =============================================================================
// PAINÉIS 3D (refeitos em 16/12/2026 a pedido do dono: "tá tudo bagunçado, ninguém
// consegue usar"). Par do Android: Scene3DCards.kt, Scene3DEnvironment.kt e
// Color3DPanel.kt. Uma pergunta por aba, cada opção é um CARTÃO com a foto dela (o
// motor calcula: scene3d/SceneMood.hpp) e cada efeito é um bloco com interruptor.
//
//   Ambiente 3D: Prontos · Luz · Chão · Efeitos · Qualidade (Environment3DView).
//   Cor 3D:      Visual · Cor · Imagem · Luz (as peças daqui, montadas no Panel3DView).
//
// As regras moram no motor (EngineSceneMood.cpp e os comandos de antes).
// =============================================================================
import SwiftUI
import UniformTypeIdentifiers

/// Tipos de cartão do motor (scene3d::SceneCard).
enum SceneCardKind: UInt32 { case mood = 0, light = 1, floor = 2 }

/// Estúdios da fonte de luz, na ordem dos ids do motor (StudioEnvironment.hpp).
let studioLightKeys = ["scene031_light_neutral", "scene_dark", "scene_product", "scene_sky", "scene_chrome", "s3d_light_photo_studio"]

enum SceneVfxSetting: UInt32 {
    case contactStrength = 0
    case heightFog = 1
    case fogFalloffHeight = 2
    case fogBaseHeight = 3

    var index: Int { Int(rawValue) }
}

// --- Peças ------------------------------------------------------------------------

/// Um cartão: a foto (ou um ícone, quando não há foto) e o nome embaixo. O escolhido tem a borda acesa.
@MainActor
struct SceneCardTile: View {
    let label: String
    var kind: SceneCardKind?
    var index = 0
    var glyph: Character?
    let on: Bool
    let id: String
    var width: CGFloat?
    let action: () -> Void
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var thumbs = MaterialThumbStore.shared
    @Environment(\.amParams) private var am
    private var radius: CGFloat { am ? 6 : 12 }
    private static let pixels = (w: 192, h: 132)
    /// Largura do cartão nas fileiras que rolam para o lado.
    static let rowWidth: CGFloat = 84
    @Environment(\.aureaMin) private var bare

    @ViewBuilder var body: some View { if bare { loose } else { classic } }
    /// Sem caixas: a foto solta e, embaixo, o nome com a bolinha.
    private var loose: some View {
        Button(action: action) {
            VStack(spacing: 4) {
                ZStack {
                    Color.clear
                    if let image = photo { Image(uiImage: image).resizable().interpolation(.high).scaledToFill() }
                    else if let glyph { CupertinoGlyph.text(glyph, size: 24, color: minInk(on)) }
                }
                .aspectRatio(CGFloat(Self.pixels.w) / CGFloat(Self.pixels.h), contentMode: .fit)
                .clipShape(RoundedRectangle(cornerRadius: 12))
                Text(label).font(minFont(on, 11.5)).foregroundStyle(minInk(on)).lineLimit(1).truncationMode(.tail)
                MinDot(on: on)
            }
            .frame(width: width).frame(maxWidth: width == nil ? .infinity : nil)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
        .accessibilityIdentifier(id)
    }
    private var classic: some View {
        Button(action: action) {
            VStack(spacing: 4) {
                ZStack {
                    on ? AureaColors.accentDim : am ? AureaColors.fxLowSurface : AureaColors.chip
                    if let image = photo {
                        Image(uiImage: image).resizable().interpolation(.high).scaledToFill()
                            .clipShape(RoundedRectangle(cornerRadius: on ? radius - 3 : radius)).padding(on ? 3 : 0)
                    } else if let glyph {
                        CupertinoGlyph.text(glyph, size: 20, color: on ? AureaColors.accent : AureaColors.muted)
                    }
                }
                .aspectRatio(CGFloat(Self.pixels.w) / CGFloat(Self.pixels.h), contentMode: .fit)
                .clipShape(RoundedRectangle(cornerRadius: radius))
                .overlay { if on { RoundedRectangle(cornerRadius: radius).strokeBorder(AureaColors.accent, lineWidth: 1.5) } }
                Text(label).font(.aurea(size: 11.5, weight: on ? .bold : .medium))
                    .foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1).truncationMode(.tail)
            }
            .frame(width: width).frame(maxWidth: width == nil ? .infinity : nil)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
        .accessibilityIdentifier(id)
    }

    private var photo: UIImage? {
        guard let kind else { return nil }
        let key = "s:\(kind.rawValue):\(index)"
        let engine = model.engine, card = UInt32(index)
        thumbs.request(key, revision: 0, size: (Self.pixels.w, Self.pixels.h)) {
            engine.sceneCardPreview(kind.rawValue, index: card, width: UInt32(Self.pixels.w), height: UInt32(Self.pixels.h))
        }
        return thumbs.image(key)
    }
}

/// Cartões numa fileira que rola para o lado: sobra lugar para os ajustes logo abaixo.
struct SceneCardRow<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.amParams) private var am
    @Environment(\.aureaMin) private var bare
    @ViewBuilder var body: some View { if bare { MinStrip(gap: 10, content: content) } else { classic } }
    private var classic: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(alignment: .top, spacing: 8, content: content).padding(.horizontal, am ? 8 : 0)
        }.padding(.vertical, am ? 4 : 8)
    }
}

/// Um efeito da cena: nome, para que serve e o interruptor. Ligado, mostra os ajustes dele.
struct SceneSwitchBlock<Content: View>: View {
    let title: String
    let hint: String
    let on: Bool
    let id: String
    let onSwitch: (Bool) -> Void
    @ViewBuilder let content: () -> Content
    @Environment(\.amParams) private var am
    var body: some View {
        if am { AmCard(AureaText.t(title), id: id, on: on, onSwitch: onSwitch, content: content) } else { classic }
    }
    private var classic: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 10) {
                VStack(alignment: .leading, spacing: 1) {
                    Text(AureaText.t(title)).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                    Text(AureaText.t(hint)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).fixedSize(horizontal: false, vertical: true)
                }.frame(maxWidth: .infinity, alignment: .leading)
                AureaToggle(checked: on, onCheckedChange: onSwitch).accessibilityHidden(true)
            }
            .padding(.horizontal, 12).padding(.vertical, 8).frame(minHeight: 56)
            .contentShape(Rectangle()).onTapGesture { onSwitch(!on) }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t(title))
            .accessibilityHint(AureaText.t(hint))
            .accessibilityValue(AureaText.t(on ? "common_on" : "common_off"))
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { onSwitch(!on) }
            .accessibilityIdentifier("\(id).switch")
            if on {
                VStack(alignment: .leading, spacing: 0, content: content).padding(.horizontal, 10).padding(.bottom, 8)
            }
        }
        .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        .padding(.vertical, 4)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(id)
    }
}

/// Título de um grupo de controles.
struct Panel3DTitle: View {
    let key: String
    @Environment(\.amParams) private var am
    @Environment(\.aureaMin) private var bare
    init(_ key: String) { self.key = key }
    var body: some View {
        if bare {
            Text(AureaText.t(key)).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1)
                .padding(.horizontal, MinDims.side).padding(.top, 12).padding(.bottom, 2).accessibilityAddTraits(.isHeader)
        } else if am {
            Text(AureaText.t(key)).font(.aurea(size: 12)).foregroundStyle(AureaColors.fxTipText).lineLimit(1)
                .padding(.horizontal, AmMetrics.inset).padding(.top, 8).padding(.bottom, 2).accessibilityAddTraits(.isHeader)
        } else { classic }
    }
    private var classic: some View {
        // 18/12/2026: título de seção do 3D — 11 pt, maiúsculas, espaçado (par do Android `Title3D`).
        Text(AureaText.t(key).uppercased()).font(.aurea(size: 11, weight: .bold)).tracking(0.8).lineLimit(1)
            .foregroundStyle(AureaColors.muted)
            .padding(.top, 18).padding(.bottom, 8).accessibilityAddTraits(.isHeader)
    }
}

struct Panel3DNote: View {
    let key: String
    @Environment(\.amParams) private var am
    init(_ key: String) { self.key = key }
    var body: some View {
        Text(AureaText.t(key)).font(.aurea(size: 12)).lineSpacing(2).foregroundStyle(AureaColors.muted)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, am ? AmMetrics.inset : 0).padding(.vertical, am ? 6 : 0)
    }
}

/// Linha "rótulo · interruptor" (a linha toda toca).
struct Panel3DToggle: View {
    let key: String
    let on: Bool
    let id: String
    let onChange: (Bool) -> Void
    @Environment(\.amParams) private var am
    var body: some View {
        if am { AmToggleRow(label: AureaText.t(key), on: on, id: id, onChange: onChange) } else { classic }
    }
    private var classic: some View {
        HStack(spacing: 0) {
            Text(AureaText.t(key)).font(.aurea(size: 14, weight: .medium)).foregroundStyle(AureaColors.text)
                .frame(maxWidth: .infinity, alignment: .leading)
            AureaToggle(checked: on, onCheckedChange: onChange).accessibilityHidden(true)
        }
        .frame(minHeight: 48).contentShape(Rectangle()).onTapGesture { onChange(!on) }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t(key))
        .accessibilityValue(AureaText.t(on ? "common_on" : "common_off"))
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { onChange(!on) }
        .accessibilityIdentifier(id)
    }
}

/// Ficha de escolha curta (qualidade, tom, modo).
struct Panel3DChoice: View {
    let label: String
    let on: Bool
    let id: String
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 12.5, weight: on ? .semibold : .regular))
                .foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 12).frame(minHeight: 34)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .frame(minHeight: PanelMetrics.touch).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier(id)
    }
}

/// Um botão grande (ícone em cima, nome embaixo).
struct Panel3DActionTile: View {
    let glyph: Character
    let key: String
    let id: String
    var locked = false
    let action: () -> Void
    @Environment(\.amParams) private var am
    var body: some View {
        if am { AmTile(glyph: glyph, label: AureaText.t(key), tag: id, locked: locked, action: action) } else { classic }
    }
    private var classic: some View {
        Button { if !locked { action() } } label: {
            // 18/12/2026: linha de 52 pt (ícone destaque + nome), par do Android `ActionRow3D`.
            HStack(spacing: 10) {
                CupertinoGlyph.text(glyph, size: 18, color: locked ? AureaColors.muted : AureaColors.accent)
                Text(AureaText.t(key)).font(.aurea(size: 14, weight: .semibold))
                    .foregroundStyle(locked ? AureaColors.muted : AureaColors.text)
                    .lineLimit(1).minimumScaleFactor(0.85)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 14)
            .frame(maxWidth: .infinity, minHeight: 52)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 14))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t(key))
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier(id)
    }
}

// --- Ambiente 3D ------------------------------------------------------------------

/// As abas do Ambiente 3D. `tab` é uma das cinco da cena.
@MainActor
struct Environment3DView: View {
    let tab: Panel3DTab
    /// Sem caixas: a Cena inteira numa aba; o que está aberto dentro dela (Chão, ou Luz/Efeitos/Qualidade).
    var fold: Binding<Panel3DTab?>? = nil
    @Environment(\.aureaMin) private var bare
    @EnvironmentObject private var model: AureaModel
    @State private var settings: [Float] = []
    @State private var vfx: [Float] = []
    /// [tem HDRI, intensidade, giro, fundo].
    @State private var environment: [Float] = [0, 1, 0, 0]
    @State private var selected: String?
    @State private var gestureOpen = false
    @Environment(\.amParams) private var am

    /// A ordem dos cartões: os ambientes primeiro, o padrão (voltar ao começo) por último.
    private static let moodOrder = Array(1...9) + [0]
    private static let floorKeys = ["s3d_floor_none", "s3d_floor_shadow", "s3d_floor_matte", "s3d_floor_mirror", "s3d_floor_wet"]
    /// Operadores de tone map do 3D, na ordem do motor (0 PBR Neutral … 5 ACES).
    private static let toneKeys = ["scene031_tonemap_neutral", "scene031_tonemap_agx", "scene031_tonemap_agx_punchy",
                                   "scene031_tonemap_agx_golden", "scene031_tonemap_uchimura", "scene031_tonemap_aces"]
    private static let qualityKeys = ["scene_auto", "scene_low", "scene_medium", "scene_high", "scene_ultra"]

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if settings.count > 30, let fold { AnyView(scene(fold)) }
            else if settings.count > 30 {
                switch tab {
                case .mood: AnyView(moods)
                case .light: AnyView(light)
                case .floor: AnyView(floor)
                case .fx: AnyView(effects)
                default: AnyView(quality)
                }
            }
        }
        .kitSide(12)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("env3d.\(tab.id)")
        .onAppear(perform: load)
        .onChange(of: model.status.modelRevision) { _ in load() }
        .onDisappear(perform: finish)
    }

    /// A CENA: o ambiente em fotos, mostrar no fundo, o chão e o resto (luz, efeitos e qualidade) dobrados.
    private func scene(_ fold: Binding<Panel3DTab?>) -> some View {
        let now = Int(settings[29]), look = Int(settings[30])
        let floorName: String = AureaText.t(Self.floorKeys.indices.contains(look) ? Self.floorKeys[look] : Self.floorKeys[0])
        let asked: Panel3DTab? = fold.wrappedValue
        return VStack(alignment: .leading, spacing: 0) {
            SceneCardRow {
                ForEach(Self.moodOrder, id: \.self) { i in
                    SceneCardTile(label: AureaText.t("s3d_mood_" + String(i)), kind: .mood, index: i, on: now == i, id: "env3d.mood.\(i)",
                                  width: 100) { set(30, Float(i)) }
                }
            }
            Panel3DToggle(key: "amin_show_background", on: environment.count > 3 && environment[3] > 0.5, id: "env3d.background") {
                _ = model.engine.setEnvironmentBackground($0); refresh()
            }
            MinFold(label: AureaText.t("fxl_floor"), value: floorName, tag: "env3d.floorRow", open: asked == .floor,
                    onOpen: { fold.wrappedValue = $0 ? .floor : nil }) { AnyView(floorRows) }
            MinFold(label: AureaText.t("amin_more_settings"), value: AureaText.t("amin_more_settings_hint"), tag: "env3d.more",
                    open: asked == .light || asked == .fx || asked == .render, onOpen: { fold.wrappedValue = $0 ? .light : nil }) {
                AnyView(light)
                AnyView(effects)
                AnyView(quality)
            }
        }
        .accessibilityElement(children: .contain).accessibilityIdentifier("env3d.moods")
    }

    private var moods: some View {
        let now = Int(settings[29])
        return AmGroup("s3d_tab_moods", id: "env3d.moods") {
            if !am { Panel3DNote("s3d_moods_hint").padding(.top, 6) }
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8, alignment: .top), count: 3), spacing: 10) {
                ForEach(Self.moodOrder, id: \.self) { i in
                    SceneCardTile(label: AureaText.t("s3d_mood_" + String(i)), kind: .mood, index: i, on: now == i, id: "env3d.mood.\(i)") { set(30, Float(i)) }
                }
            }.padding(.vertical, am ? 4 : 8).padding(.horizontal, am ? 8 : 0)
            backgroundToggle
        }
    }

    /// O panorama da luz aparece atrás da cena (senão ele só ilumina e reflete).
    private var backgroundToggle: some View {
        Panel3DToggle(key: "s3d_show_background", on: environment.count > 3 && environment[3] > 0.5, id: "env3d.background") {
            _ = model.engine.setEnvironmentBackground($0); refresh()
        }
    }

    /// Uma fonte por vez: escolher um estúdio tira a imagem 360° (a ponte faz numa mutação só).
    private var light: some View {
        let hdr = environment[0] >= 0.5
        return AmGroup("s3d_tab_light", id: "env3d.light") {
            SceneCardRow {
                ForEach(studioLightKeys.indices, id: \.self) { i in
                    let on = !hdr && Int(settings[0]) == i
                    SceneCardTile(label: AureaText.t(studioLightKeys[i]), kind: .light, index: i, on: on, id: "panel3d.light.\(i)",
                                  width: SceneCardTile.rowWidth) { if !on { set(0, Float(i)) } }
                }
                // Acesa, toca de novo para trocar a imagem.
                SceneCardTile(label: AureaText.t("s3d_light_yours"), glyph: CupertinoGlyph.Photo, on: hdr, id: "panel3d.light.hdr",
                              width: SceneCardTile.rowWidth) { pickHdri() }
            }
            rule("panel_intensidade", environment[1] * 100, 0...400, "%", 100, "ambiente") {
                _ = model.engine.setEnvironmentIntensity($0 / 100, rotation: environment[2]); refresh()
            }
            rule("pn_env_rotate_light", environment[2], -360...360, "°", 0, "ambiente") {
                _ = model.engine.setEnvironmentIntensity(environment[1], rotation: $0); refresh()
            }
            rule("s3d_brightness", settings[4] * 100, 1...400, "%", 100, "exposicao 3D") { set(4, $0 / 100) }
            if fold == nil { backgroundToggle }
        }
    }

    /// O tipo num cartão; embaixo, só o que vale para ele.
    private var floor: some View {
        AmGroup("s3d_tab_floor", id: "env3d.floor") { floorRows }
    }
    private var floorRows: some View {
        let look = Int(settings[30])
        return VStack(alignment: .leading, spacing: 0) {
            SceneCardRow {
                ForEach(Self.floorKeys.indices, id: \.self) { i in
                    SceneCardTile(label: AureaText.t(Self.floorKeys[i]), kind: .floor, index: i, on: look == i, id: "panel3d.floor.\(i)",
                                  width: SceneCardTile.rowWidth) { if look != i { set(31, Float(i)) } }
                }
            }
            if look == 0 {
                Panel3DNote("s3d_floor_none_hint")
            } else {
                if look >= 2 {
                    EnvColorRow(key: "fxl_floor_color", linear: Array(settings[20...22]), parameter: 18,
                                gesture: "cor do chao", tag: "env3d.floor.color") { set($0, $1) }
                    rule("fx027_reflection", settings[24] * 100, 0...100, "%", 50, "chao 3D") { set(22, $0 / 100) }
                    rule("s3d_floor_blur", settings[23] * 100, 0...100, "%", 35, "chao 3D") { set(21, $0 / 100) }
                }
                if look == 4 {
                    rule("s3d_floor_water", settings[18] * 100, 1...100, "%", 60, "chao molhado") { set(16, $0 / 100) }
                    rule("scene052_puddle_size", settings[19], 20...2000, "px", 260, "chao molhado", step: 10) { set(17, $0) }
                }
                rule("env3d_floor_contact", settings[25] * 100, 0...100, "%", 80, "chao 3D") { set(23, $0 / 100) }
                rule("s3d_floor_size", settings[26], 1...100, "", 6, "chao 3D", step: 0.5, decimals: 1) { set(24, $0) }
            }
        }
    }

    /// Cada efeito liga no interruptor e mostra os ajustes ali mesmo.
    private var effects: some View {
        let rays = min(max(Int(settings[27]), 0), 2)
        return VStack(alignment: .leading, spacing: 0) {
            if !am { Color.clear.frame(height: 4) }
            SceneFogControls()
            SceneSwitchBlock(title: "s3d_fx_glow", hint: "s3d_fx_glow_hint", on: settings[5] > 0.5, id: "env3d.bloom", onSwitch: { set(5, $0 ? 1 : 0) }) {
                rule("ui3d_bloom_strength", settings[6] * 100, 0...400, "%", 60, "bloom 3D") { set(6, $0 / 100) }
                rule("s3d_fx_glow_from", settings[7] * 100, 0...400, "%", 125, "bloom 3D") { set(7, $0 / 100) }
            }
            SceneSwitchBlock(title: "s3d_fx_corners", hint: "s3d_fx_corners_hint", on: settings[15] > 0.5, id: "env3d.ao", onSwitch: { set(13, $0 ? 1 : 0) }) {
                rule("scene051_ao_strength", settings[16] * 100, 0...300, "%", 100, "oclusao 3D", step: 5) { set(14, $0 / 100) }
                rule("scene051_ao_radius", settings[17] * 100, 2...20, "%", 7, "oclusao 3D", step: 0.5) { set(15, $0 / 100) }
                if vfx.count > SceneVfxSetting.contactStrength.index {
                    rule("scene3d_vfx_contact_strength", vfx[SceneVfxSetting.contactStrength.index] * 100, 0...200, "%", 100, "sombras de contato") {
                        _ = model.engine.setSceneVfxSetting(SceneVfxSetting.contactStrength.rawValue, value: $0 / 100); refresh()
                    }
                }
            }
            // Traçado de raios (beta): ligado começa no Médio; o aparelho com pouca memória fica nele (motor).
            SceneSwitchBlock(title: "s3d_fx_rays", hint: "s3d_fx_rays_hint", on: rays > 0, id: "env3d.rt", onSwitch: { set(28, $0 ? 1 : 0) }) {
                if am {
                    AmChoiceRow(label: AureaText.t("s3d_tab_quality"), options: [AureaText.t("f2_rt_medium"), AureaText.t("f2_rt_high")],
                                selected: rays - 1, tag: "env3d.rt.mode") { if rays != $0 + 1 { set(28, Float($0 + 1)) } }
                } else {
                HStack(spacing: 6) {
                    ForEach([1, 2], id: \.self) { mode in
                        let name = AureaText.t(mode == 1 ? "f2_rt_medium" : "f2_rt_high")
                        Panel3DChoice(label: name, on: rays == mode, id: "env3d.rt.\(mode)") { if rays != mode { set(28, Float(mode)) } }
                            .accessibilityLabel(String(format: AureaText.t("f2_rt_mode_a11y"), name))
                    }
                }
                }
                rule("f2_rt_gi", settings[28] * 100, 0...200, "%", 100, "tracado de raios 3D", step: 5) { set(29, $0 / 100) }
            }
            if am {
                AmCard(AureaText.t("s3d_fx_particles"), id: "env3d.particles") {
                    AmNavRow(glyph: CupertinoGlyph.Plus, label: AureaText.t("scene3d_vfx_snow"), tag: "env3d.vfx.100") { addParticles(100) }
                    AmNavRow(glyph: CupertinoGlyph.Plus, label: AureaText.t("scene3d_vfx_surface_spray"), tag: "env3d.vfx.101") { addParticles(101) }
                }
            } else {
            Panel3DTitle("s3d_fx_particles")
            HStack(spacing: 8) {
                Panel3DChoice(label: AureaText.t("scene3d_vfx_snow"), on: false, id: "env3d.vfx.100") { addParticles(100) }
                Panel3DChoice(label: AureaText.t("scene3d_vfx_surface_spray"), on: false, id: "env3d.vfx.101") { addParticles(101) }
            }
            }
        }
    }

    @ViewBuilder private var quality: some View {
        if am {
            AmCard(AureaText.t("s3d_tab_quality"), id: "env3d.quality") {
                choiceRow("s3d_sharpness", Self.qualityKeys, at: 2, id: "env3d.quality")
                choiceRow("s3d_tone", Self.toneKeys, at: 3, id: "env3d.tonemap")
            }
        } else { classicQuality }
    }
    private func choiceRow(_ title: String, _ keys: [String], at param: Int, id: String) -> some View {
        let now = Int(settings[param])
        return AmChoiceRow(label: AureaText.t(title), options: keys.map { AureaText.t($0) }, selected: now, tag: id) {
            if $0 != now { set(UInt32(param), Float($0)) }
        }
    }
    private var classicQuality: some View {
        VStack(alignment: .leading, spacing: 0) {
            Panel3DTitle("s3d_sharpness")
            choices(Self.qualityKeys, at: 2, id: "env3d.quality")
            Panel3DNote("s3d_sharpness_hint")
            Panel3DTitle("s3d_tone")
            choices(Self.toneKeys, at: 3, id: "env3d.tonemap")
            Panel3DNote("s3d_tone_hint")
        }
    }
    private func choices(_ keys: [String], at param: Int, id: String) -> some View {
        AureaFlowLayout(hGap: 6, vGap: 0) {
            ForEach(keys.indices, id: \.self) { i in
                let on = Int(settings[param]) == i
                Panel3DChoice(label: AureaText.t(keys[i]), on: on, id: "\(id).\(i)") { if !on { set(UInt32(param), Float(i)) } }
            }
        }
    }

    /// Régua da cena: um passo de desfazer por arrasto.
    private func rule(_ key: String, _ value: Float, _ range: ClosedRange<Float>, _ unit: String, _ reset: Float, _ gesture: String,
                      step: Float = 1, decimals: Int = 0, _ write: @escaping (Float) -> Void) -> some View {
        T3DRow(label: AureaText.t(key), value: value, step: step, range: range, unit: unit, decimals: decimals, reset: reset,
               selected: selected == key, onSelect: { selected = key },
               onStart: { begin(gesture) }, onValue: write, onEnd: finish,
               onCommit: { begin(gesture); write($0); finish() })
    }
    private func begin(_ label: String) { finish(); gestureOpen = true; model.beginGesture(label) }
    private func finish() { if gestureOpen { gestureOpen = false; model.endGesture() } }
    private func load() {
        settings = model.engine.sceneSettings().map(\.floatValue)
        vfx = model.engine.sceneVfxSettings().map(\.floatValue)
        let values = model.engine.environment().map(\.floatValue)
        environment = values.count >= 3 ? values : [0, 1, 0, 0]
    }
    private func refresh() { load(); model.refreshModel(force: true) }
    private func set(_ index: UInt32, _ value: Float) {
        _ = model.engine.setSceneSetting(index, value: value); refresh()
    }
    private func addParticles(_ preset: UInt32) {
        finish()
        let previous = model.primarySelection
        model.addParticles(preset)
        if let now = model.primarySelection, now != previous { model.panel = .particles }
    }
    private func pickHdri() { finish(); pickSceneHdri(model, object: nil) }
}

/// A imagem 360° (HDR, EXR ou ZIP) da cena (`object` nulo) ou só de um objeto.
@MainActor func pickSceneHdri(_ model: AureaModel, object: Int64?) {
    let types: [UTType] = [UTType(filenameExtension: "hdr") ?? .data, UTType(filenameExtension: "exr") ?? .data, .zip, .image, .data]
    DocumentImportPicker.present(types: types) { urls in
        guard let url = urls?.first else { return }
        model.importMedia(url: url, kind: .hdri, objectHDRI: object, showHDRIBackground: object == nil)
    }
}

/// 0.4.6: a NÉVOA da cena (volumétrica, com raios de luz) — nos Efeitos do ambiente e na
/// aba Névoa da câmera: é a névoa que a câmera vê, um ajuste só. Par do `SceneFogSection`.
@MainActor
struct SceneFogControls: View {
    @EnvironmentObject private var model: AureaModel
    @State private var settings: [Float] = []
    @State private var vfx: [Float] = []
    @Environment(\.amParams) private var am
    private func load() {
        settings = model.engine.sceneSettings().map(\.floatValue)
        vfx = model.engine.sceneVfxSettings().map(\.floatValue)
    }
    private func set(_ index: UInt32, _ value: Float) {
        _ = model.engine.setSceneSetting(index, value: value)
        load(); model.refreshModel(force: true)
    }
    private func setVfx(_ parameter: SceneVfxSetting, _ value: Float) {
        _ = model.engine.setSceneVfxSetting(parameter.rawValue, value: value)
        load(); model.refreshModel(force: true)
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if settings.count >= 15 {
                SceneSwitchBlock(title: "s3d_fx_fog", hint: "s3d_fx_fog_hint", on: settings[9] > 0.5, id: "env3d.fog", onSwitch: { set(9, $0 ? 1 : 0) }) {
                    // Densidade em "por 10 mil px": 6 = névoa leve, 30 = cerração.
                    NativePanelRuler(label: AureaText.t("scene046_fog_density"), value: settings[10] * 10000, step: 0.5, range: 0...200,
                                     decimals: 1, reset: 6, keypad: true) { set(10, $0 / 10000) }
                    NativePanelRuler(label: AureaText.t("scene046_fog_rays"), value: settings[11] * 100, step: 5, range: 0...800,
                                     unit: "%", reset: 100, keypad: true) { set(11, $0 / 100) }
                    // 1.2.0 (relatório #22): a cor da neblina (antes fixa no cinza-azulado).
                    EnvColorRow(key: "fxl_fog_color", linear: Array(settings[12...14]), parameter: 25,
                                gesture: "cor da neblina", tag: "env3d.fog.color") { set($0, $1) }
                    if vfx.count > SceneVfxSetting.fogBaseHeight.index { heightControls }
                }
            }
        }
        .onAppear { load() }.onChange(of: model.status.modelRevision) { _ in load() }
    }

    @ViewBuilder private var heightControls: some View {
        let on = vfx[SceneVfxSetting.heightFog.index] > 0.5
        Panel3DToggle(key: "scene3d_vfx_fog_height", on: on, id: "env3d.vfx.fog.height") { setVfx(.heightFog, $0 ? 1 : 0) }
        if on {
            NativePanelRuler(label: AureaText.t("scene3d_vfx_fog_thickness"),
                             value: vfx[SceneVfxSetting.fogFalloffHeight.index], step: 0.1, range: 0.1...50,
                             unit: "m", decimals: 1, reset: 3, keypad: true,
                             identifier: "env3d.vfx.fog.falloff") { setVfx(.fogFalloffHeight, $0) }
            NativePanelRuler(label: AureaText.t("scene3d_vfx_fog_base"),
                             value: vfx[SceneVfxSetting.fogBaseHeight.index], step: 0.1, range: -50...50,
                             unit: "m", decimals: 1, reset: 0, keypad: true,
                             identifier: "env3d.vfx.fog.base") { setVfx(.fogBaseHeight, $0) }
            if !am { Panel3DNote("scene3d_vfx_fog_base_hint") }
        }
    }
}

// --- Cor 3D -----------------------------------------------------------------------

/// Uma bola de material (64) com o nome embaixo.
@MainActor
struct LookBall: View {
    let label: String
    let image: UIImage?
    let fallback: [Float]
    let on: Bool
    let id: String
    var wide = false
    var paid = false
    let action: () -> Void
    @EnvironmentObject private var model: AureaModel
    @Environment(\.paramRowMinimal) private var style3d
    @Environment(\.amParams) private var am
    private var radius: CGFloat { am ? 6 : 14 }
    @Environment(\.aureaMin) private var bare
    var body: some View {
        if bare { loose } else if style3d || am { tile } else { ball }
    }
    /// Sem caixas: a bola solta, o nome e a bolinha.
    private var loose: some View {
        MinItem(label: label, on: on, tag: id, width: nil, figure: 54, enabled: model.selectedLayer?.locked != true, onTap: action) {
            MaterialBallView(image: image, fallback: AureaColorSpace.color(fallback), size: 54)
                .overlay(alignment: .topTrailing) { if paid { HyperLockBadge() } }
        }
        .accessibilityLabel(paid ? label + " · " + AureaText.t("hyper_title") : label)
    }
    /// 18/12/2026: ladrilho do 3D — quadrado arredondado com a bola, o nome embaixo (2 linhas).
    /// Par do Android `LookTile3D`. A grade (4 colunas iguais) dá a largura.
    private var tile: some View {
        Button(action: action) {
            VStack(spacing: 5) {
                GeometryReader { geo in
                    MaterialBallView(image: image, fallback: AureaColorSpace.color(fallback), size: geo.size.width * 0.66)
                        .frame(width: geo.size.width, height: geo.size.width)
                }
                .aspectRatio(1, contentMode: .fit)
                .background(on ? AureaColors.accentDim : am ? AureaColors.fxLowSurface : AureaColors.chip, in: RoundedRectangle(cornerRadius: radius))
                .overlay { if on { RoundedRectangle(cornerRadius: radius).strokeBorder(AureaColors.accent, lineWidth: 1.5) } }
                .overlay(alignment: .topTrailing) { if paid { HyperLockBadge() } }
                Text(label).font(.aurea(size: 11, weight: on ? .bold : .medium))
                    .foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                    .multilineTextAlignment(.center).lineLimit(2, reservesSpace: true)
            }
            .frame(maxWidth: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(model.selectedLayer?.locked == true)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(paid ? label + " · " + AureaText.t("hyper_title") : label)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
        .accessibilityIdentifier(id)
    }
    private var ball: some View {
        Button(action: action) {
            VStack(spacing: 5) {
                MaterialBallView(image: image, fallback: AureaColorSpace.color(fallback), size: 56)
                    .padding(4)
                    .overlay(Circle().stroke(on ? AureaColors.accent : AureaColors.border, lineWidth: on ? 2.5 : 1))
                    .frame(width: 64, height: 64)
                    .overlay(alignment: .topTrailing) { if paid { HyperLockBadge() } }
                Text(label).font(.aurea(size: 12.5, weight: on ? .bold : .medium))
                    .foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                    .multilineTextAlignment(.center).lineLimit(wide ? 2 : 1, reservesSpace: true)
            }
            .frame(width: wide ? 92 : 76)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(model.selectedLayer?.locked == true)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(paid ? label + " · " + AureaText.t("hyper_title") : label)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
        .accessibilityIdentifier(id)
    }
}

/// VISUAL do modelo, da forma e os metais do texto 3D (a ordem de Engine::apply_model_material_preset);
/// o aceso é o que o objeto usa agora.
@MainActor
struct ModelLookGallery: View {
    let layerId: Int64
    let look: Int32
    let presets: [Int]
    var compact = false
    let apply: (Int) -> Void
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var thumbs = MaterialThumbStore.shared
    @Environment(\.amParams) private var am

    private static let looks: [(String, [Float])] = [
        ("m3d_look_original", [0.73, 0.74, 0.78, 1]), ("m3d_look_plastic", [0.89, 0.89, 0.9, 1]),
        ("m3d_look_matte", [0.61, 0.61, 0.62, 1]), ("m3d_look_metal", [0.56, 0.58, 0.62, 1]),
        ("m3d_look_chrome", [0.95, 0.96, 0.98, 1]), ("m3d_look_gold", [1, 0.77, 0.34, 1]),
        ("m3d_look_glass", [0.78, 0.92, 1, 0.6]), ("m3d_look_neon", [0.08, 0.85, 1, 1]),
        ("m3d_metal_aluminum", [0.88, 0.90, 0.91, 1]),
        ("m3d_metal_brushed_aluminum", [0.72, 0.75, 0.78, 1]),
        ("m3d_metal_polished_chrome", [0.74, 0.77, 0.80, 1]),
        ("m3d_metal_stainless", [0.57, 0.61, 0.65, 1]),
        ("m3d_metal_copper", [0.88, 0.64, 0.52, 1]),
        ("m3d_metal_hammered_copper", [0.73, 0.46, 0.33, 1]),
        ("m3d_metal_brass", [0.85, 0.71, 0.44, 1]),
        ("m3d_metal_brushed_gold", [0.91, 0.73, 0.40, 1]),
        ("m3d_metal_titanium", [0.67, 0.72, 0.76, 1]),
        ("m3d_metal_dark_steel", [0.41, 0.44, 0.48, 1]),
        // 18.. = a biblioteca de materiais realistas (scene3d::kMaterialLibrary, na mesma ordem).
        ("mat_lib_glass", [0.86, 0.94, 0.92, 1]),
        ("mat_lib_frosted", [0.81, 0.86, 0.87, 1]),
        ("mat_lib_crystal", [0.94, 0.96, 1, 1]),
        ("mat_lib_water", [0.6, 0.84, 0.87, 1]),
        ("mat_lib_ice", [0.77, 0.9, 0.96, 1]),
        ("mat_lib_plastic", [0.25, 0.51, 0.81, 1]),
        ("mat_lib_rubber", [0.16, 0.16, 0.17, 1]),
        ("mat_lib_fabric", [0.58, 0.61, 0.67, 1]),
        ("mat_lib_velvet", [0.49, 0.11, 0.21, 1]),
        ("mat_lib_leather", [0.51, 0.32, 0.18, 1]),
        ("mat_lib_wood", [0.71, 0.54, 0.36, 1]),
        ("mat_lib_marble", [0.93, 0.93, 0.91, 1]),
        ("mat_lib_concrete", [0.66, 0.66, 0.64, 1]),
        ("mat_lib_skin", [0.81, 0.62, 0.53, 1]),
        ("mat_lib_wax", [0.93, 0.83, 0.64, 1]),
        ("mat_lib_porcelain", [0.93, 0.93, 0.91, 1]),
        ("mat_lib_car_paint", [0.67, 0.09, 0.11, 1]),
        ("mat_lib_pearl", [0.91, 0.89, 0.86, 1]),
        ("mat_lib_old_gold", [0.87, 0.69, 0.35, 1]),
        ("mat_lib_tempered", [0.55, 0.58, 0.71, 1]),
    ]

    @Environment(\.inMinStrip) private var inStrip
    @Environment(\.aureaMin) private var bare
    @ViewBuilder var body: some View {
        if inStrip { balls } else if bare { MinStrip { balls } } else { grid }
    }
    private var balls: some View {
        ForEach(presets, id: \.self) { preset in
            let on = look == Int32(preset)
            LookBall(label: AureaText.t(Self.looks[preset].0), image: lookThumb(preset), fallback: Self.looks[preset].1, on: on,
                     id: "panel3d.look.\(preset)", wide: !compact) { if !on { apply(preset) } }
        }
    }
    private var grid: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8, alignment: .top), count: 5), spacing: 10) { balls }
            .padding(.vertical, am ? 4 : 8).padding(.horizontal, am ? 8 : 0)
    }

    private func lookThumb(_ preset: Int) -> UIImage? {
        let key = "l:\(layerId):\(preset)"
        let engine = model.engine, target = layerId
        thumbs.request(key, revision: 0) {
            engine.modelMaterialPresetPreview(target, preset: UInt32(preset), size: materialThumbSide)
        }
        return thumbs.image(key)
    }
}

/// POSIÇÃO (v76): assentar no chão, centralizar e ajustar à tela — um passo de desfazer cada.
@MainActor
struct ModelPlaceRow: View {
    let layerId: Int64
    @EnvironmentObject private var model: AureaModel
    @Environment(\.amParams) private var am
    var body: some View {
        AmGroup("m3d_place", id: "panel3d.place", classicTitle: true) {
            HStack(spacing: 8) {
                tile(CupertinoGlyph.ArrowDownToLine, "m3d_place_ground", "ground", 0)
                tile(CupertinoGlyph.SmallcircleCircle, "m3d_place_center", "center", 1)
                tile(CupertinoGlyph.Fullscreen, "m3d_place_fit", "fit", 2)
            }.padding(.vertical, am ? 3 : 6).padding(.horizontal, am ? 6 : 0)
        }
    }
    private func tile(_ glyph: Character, _ key: String, _ id: String, _ mode: UInt32) -> some View {
        Panel3DActionTile(glyph: glyph, key: key, id: "panel3d.place.\(id)", locked: model.selectedLayer?.locked == true) {
            model.commitPendingCommands()
            if model.engine.placeModelLayer(layerId, mode: mode) { model.refreshModel(force: true) }
        }
    }
}

/// Bits dos canais do material no motor: R, G, B, opacidade, metal, rugosidade; v76: brilho R, G, B
/// (6..8) e a força do brilho (9).
let model3DColorMask: UInt32 = 7
let model3DGlowMask: UInt32 = 0x1C0

/// COR do modelo importado e da forma 3D: "Tudo" ou uma parte, a cor e as réguas
/// (o ◆ fica na coluna da esquerda, na linha escolhida).
@MainActor
struct Model3DColorView: View {
    let layerId: Int64
    /// A forma 3D (nula = modelo importado): as fichas usam os nomes das partes e a parte do palco.
    let shapeKind: Int?
    /// Só "Aplicar em", metálico e rugosidade (a aba Material sem caixas).
    var brief = false
    /// A linha de textura de UM material (`Panel3DView.materialTextureRow`).
    let textureRow: (UInt32) -> AnyView
    @Environment(\.aureaMin) private var bare
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var shape = Shape3DState.shared
    @State private var materials: [[Float]] = []
    /// v76: o BRILHO (emissão) do alvo no cabeçote — {R, G, B lineares, força}.
    @State private var glow: [Float] = []
    /// −1 = o objeto inteiro; senão o material (a parte, na forma 3D). A mesma escolha da aba Visual.
    @ObservedObject private var pick = ModelPartPick.shared
    @Environment(\.amParams) private var am
    private var target: Int {
        let wanted = shapeKind != nil ? shape.part(model) : pick.of(layerId)
        return materials.contains(where: { Int($0[0]) == wanted }) ? wanted : -1
    }
    private var engineTarget: UInt32 { target < 0 ? UInt32.max : UInt32(target) }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if materials.isEmpty {
                Panel3DNote("m3d_no_materials").padding(.top, 10)
            } else {
                let values = materials.first(where: { Int($0[0]) == target }) ?? materials[0]
                if brief {
                    MaterialTargetPicker(layerId: layerId, shapeKind: shapeKind, materials: materials, target: target, tag: "panel3d.lookTarget", titleKey: "m3d_apply_to")
                    slider("pn_t3d_metallic", values[6], param: 4, id: "panel3d.mat.metal")
                    slider("pn_t3d_roughness", values[7], param: 5, id: "panel3d.mat.rough")
                } else {
                AmGroup("ui3d_tab_material", id: "panel3d.material") {
                MaterialTargetPicker(layerId: layerId, shapeKind: shapeKind, materials: materials, target: target, tag: "panel3d.materialPicker")
                colorRow("panel_cor", linear: [values[2], values[3], values[4]], firstParam: 0, mask: model3DColorMask,
                         tag: "panel3d.mat.color", gesture: "cor do modelo 3D")
                if !bare {
                    slider("pn_t3d_metallic", values[6], param: 4, id: "panel3d.mat.metal")
                    slider("pn_t3d_roughness", values[7], param: 5, id: "panel3d.mat.rough")
                }
                slider("panel_opacidade", values[5], param: 3, id: "panel3d.mat.opacity")
                }
                // BRILHO (v76): a luz própria do material (emissão) — cor e intensidade, cada uma com ◆.
                if glow.count >= 4 {
                    AmGroup("m3d_glow", id: "panel3d.glow") {
                    slider("m3d_glow", glow[3], param: 9, id: "panel3d.mat.glow.strength", maxPct: 2000)
                    colorRow("m3d_glow_color", linear: [glow[0], glow[1], glow[2]], firstParam: 6, mask: model3DGlowMask,
                             tag: "panel3d.mat.glow.color", gesture: "brilho do modelo 3D")
                    }
                }
                // MATERIAL AVANÇADO: vidro, verniz, tecido, pele, brilho e marcas (só no fluxo em cartões).
                if am { MaterialLobeCards(layerId: layerId, target: target) }
                // A textura DESTE material (arquivo ou camada da timeline).
                if shapeKind == nil && target >= 0 { textureRow(UInt32(target)) }
                }
            }
        }
        .kitSide(12).padding(.top, am ? 0 : 6)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel3d.colorTab")
        .onAppear(perform: load)
        // Otimização geral: relê pela `curveRevision` (no gesto, só com conteúdo ou keyframe novo).
        .onChange(of: model.curveRevision) { _ in load() }
        .onChange(of: model.localPlayhead) { _ in load() }
        .onChange(of: layerId) { _ in load() }
        .onChange(of: target) { _ in load() }
    }

    private func load() {
        let flat = model.engine.materials(forLayer: layerId).map(\.floatValue)
        materials = stride(from: 0, to: flat.count - flat.count % 8, by: 8).map { Array(flat[$0..<($0 + 8)]) }
        glow = model.engine.materialEmission(layerId, material: engineTarget).map(\.floatValue)
    }
    private func refresh() { model.refreshModel(force: true); load() }
    private func lookOf(_ mask: UInt32) -> KeyframeLook {
        let targets: Set<UInt32> = target < 0 ? Set(materials.map { UInt32($0[0]) }) : [UInt32(target)]
        let keys = (model.keysForLayer(layerId) ?? []).filter {
            $0.property == 37 && targets.contains($0.effectIndex) && (mask >> $0.paramIndex) & 1 == 1
        }
        return keys.contains { $0.time == model.localPlayhead } ? .keyHere : keys.isEmpty ? .none : .animated
    }
    private func toggleKeys(_ mask: UInt32) {
        guard model.selectedLayer?.locked != true else { return }
        model.commitPendingCommands()
        if model.engine.toggleMaterialKeys(layerId, material: engineTarget, paramMask: mask) { refresh() }
    }
    private func write(_ param: UInt32, _ value: Float) {
        guard value.isFinite else { return }
        // v76: a força do brilho (9) passa de 1 (até kMaterialEmissionMax = 20).
        _ = model.engine.setMaterial(forLayer: layerId, index: engineTarget, param: param,
                                     value: value.clamped(to: param == 9 ? 0...20 : 0...1))
        refresh()
    }
    /// Uma cor do material (a do modelo, ou a do BRILHO na v76): amostra grande; tocar escolhe a
    /// linha (o ◆ da esquerda marca R, G e B juntos — `mask`). `linear` = os três canais a partir de `firstParam`.
    private func colorRow(_ key: String, linear: [Float], firstParam: UInt32, mask: UInt32, tag: String, gesture: String) -> some View {
        let display = AureaColorSpace.engineToDisplay([linear[0], linear[1], linear[2], 1])
        let look = lookOf(mask)
        let keys = Model3DKeyTarget.shared
        let toggle = { toggleKeys(mask) }
        let open = {
            guard model.selectedLayer?.locked != true else { return }
            keys.claim(tag, look: look, toggle: toggle)
            model.beginGesture(gesture)
            let target = layerId, index = engineTarget
            model.colorSheet = ColorSheetRequest(title: AureaText.t(key), initial: display, withAlpha: false, onChange: { r, g, b, _ in
                guard model.primarySelection == target else { return }
                let next = AureaColorSpace.displayToEngine(r, g, b, 1)
                for c in 0..<3 { _ = model.engine.setMaterial(forLayer: target, index: index, param: firstParam + UInt32(c), value: next[c]) }
                refresh()
            }, onDone: { model.endGesture() })
        }
        if am {
            return AnyView(AmColorRow(label: AureaText.t(key), rgba: display, tag: tag, look: look, onKey: toggle, onTap: open))
        }
        DispatchQueue.main.async { keys.sync(tag, look: look, toggle: toggle) }
        return AnyView(HStack(spacing: 4) {
            Text(AureaText.t(key)).font(.aurea(size: 14, weight: .semibold))
                .foregroundStyle(look == .none ? AureaColors.text : AureaColors.accent)
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
                .onTapGesture { keys.claim(tag, look: look, toggle: toggle) }
            Button(action: open) { ColorDot3D(rgba: display) }
            .buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t(key)).accessibilityIdentifier("\(tag).picker")
        }
        .frame(minHeight: 60)
        .padding(.horizontal, 6)
        .background(RoundedRectangle(cornerRadius: 10).fill(keys.tag == tag ? AureaColors.accent.opacity(0.12) : Color.clear))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(tag))
    }
    /// Régua grande de um canal (0–100 %; a força do brilho vai a `maxPct`), com o ◆ dela.
    private func slider(_ key: String, _ value01: Float, param: UInt32, id: String, maxPct: Float = 100) -> some View {
        let look = lookOf(1 << param)
        let keys = Model3DKeyTarget.shared
        let toggle = { toggleKeys(1 << param) }
        DispatchQueue.main.async { keys.sync(id, look: look, toggle: toggle) }
        return NativePanelRuler(label: AureaText.t(key), value: value01 * 100, step: maxPct > 100 ? 5 : 0.5, range: 0...maxPct, unit: "%", decimals: 0, keypad: true,
                                look: look, toggleKey: am ? toggle : nil, selected: keys.tag == id, onSelect: { keys.claim(id, look: look, toggle: toggle) },
                                identifier: id) { keys.claim(id, look: look, toggle: toggle); write(param, $0 / 100) }
    }
}

// =============================================================================
// SELETOR DE MATERIAL (18/12/2026, rascunho do dono: "materials [ campo ]" ligado a
// um cartão com a lista, a escolhida marcada). Substitui a fileira de fichas
// "Tudo · Frente · Trás · Direita…" que saía cortada da tela: uma linha com o
// material escolhido; tocar abre o cartão logo abaixo, preso à linha por um fio,
// com todos os materiais (bola + nome). A escolhida tem a borda tracejada e o ✓;
// escolher fecha o cartão. Par do Android: `MaterialPicker` (MaterialPicker.kt).
// =============================================================================

/// Uma opção do seletor: `id` −1 = o objeto inteiro.
struct MaterialOption: Identifiable {
    let id: Int
    let label: String
    let image: UIImage?
    let fallback: Color
    let tag: String
}

struct MaterialPickerView: View {
    let title: String
    let options: [MaterialOption]
    let selected: Int
    let tag: String
    let onPick: (Int) -> Void
    @State private var open = false
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.amParams) private var am

    private var current: MaterialOption? { options.first(where: { $0.id == selected }) ?? options.first }

    @Environment(\.aureaMin) private var bare
    var body: some View {
        if bare { AnyView(loose) } else if am { AnyView(amPicker) } else { AnyView(classic) }
    }
    /// Sem caixas: as partes em bolas numa fileira; um toque escolhe quem recebe.
    @ViewBuilder private var loose: some View {
        if let current {
            MinFold(label: AureaText.t("m3d_apply_to"), value: current.label, tag: tag, open: open, onOpen: { open = $0 }) {
                MinStrip(tag: "\(tag).card") {
                    ForEach(options) { option in
                        MinItem(label: option.label, on: option.id == current.id, tag: option.tag, width: nil, figure: 44,
                                onTap: { if option.id != current.id { onPick(option.id) } }) {
                            MaterialBallView(image: option.image, fallback: option.fallback, size: 44)
                        }
                    }
                }
            }
        }
    }
    /// Jeito do Alight Motion: rótulo · caixa com a bola e o nome; tocar abre a lista embaixo.
    @ViewBuilder private var amPicker: some View {
        if let current {
            VStack(spacing: 0) {
                HStack(spacing: 0) {
                    AmLabel(label: title)
                    Button { withAnimation(reduceMotion ? nil : .easeOut(duration: 0.16)) { open.toggle() } } label: {
                        HStack(spacing: 8) {
                            MaterialBallView(image: current.image, fallback: current.fallback, size: 26)
                            Text(current.label).font(.aurea(size: 13)).foregroundStyle(AureaColors.text).lineLimit(1)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            CupertinoGlyph.text(CupertinoGlyph.ChevronDown, size: 12, color: AureaColors.fxListIcon)
                                .rotationEffect(.degrees(open ? 180 : 0))
                        }
                        .padding(.horizontal, 8).frame(height: 38)
                        .background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: 6))
                        .frame(minHeight: AmMetrics.row).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 1))
                    .accessibilityLabel(title).accessibilityValue(current.label)
                    .accessibilityHint(AureaText.t("mat3d_picker_hint")).accessibilityIdentifier(tag)
                }
                .padding(.trailing, 8)
                if open {
                    ScrollView(.vertical, showsIndicators: false) {
                        VStack(spacing: 0) {
                            ForEach(options) { option in amOption(option, on: option.id == current.id) }
                        }
                    }
                    .frame(height: min(264, CGFloat(options.count) * AmMetrics.row))
                    .background(AureaColors.fxLowSurface)
                    .clipShape(RoundedRectangle(cornerRadius: AmMetrics.radius))
                    .padding(.horizontal, 8).padding(.vertical, 4)
                    .accessibilityIdentifier("\(tag).card")
                }
            }
        }
    }
    private func amOption(_ option: MaterialOption, on: Bool) -> some View {
        Button {
            withAnimation(reduceMotion ? nil : .easeOut(duration: 0.14)) { open = false }
            if !on { onPick(option.id) }
        } label: {
            HStack(spacing: 10) {
                MaterialBallView(image: option.image, fallback: option.fallback, size: 28)
                Text(option.label).font(.aurea(size: 13)).foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
                if on { CupertinoGlyph.text(CupertinoGlyph.CheckmarkAlt, size: 14, color: AureaColors.accent).accessibilityHidden(true) }
            }
            .padding(.horizontal, 10).frame(height: AmMetrics.row)
            .background(on ? AureaColors.fxSegmentPick : Color.clear)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityLabel(option.label)
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier(option.tag)
    }

    @ViewBuilder private var classic: some View {
        if let current {
            VStack(spacing: 0) {
                Button {
                    withAnimation(reduceMotion ? nil : .easeOut(duration: 0.2)) { open.toggle() }
                } label: {
                    HStack(spacing: 0) {
                        Text(title).font(.aurea(size: 13, weight: .medium)).foregroundStyle(AureaColors.muted)
                        Spacer(minLength: 8)
                        MaterialBallView(image: current.image, fallback: current.fallback, size: 28)
                        Text(current.label).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
                            .lineLimit(1).padding(.leading, 8)
                        Text(String(CupertinoGlyph.ChevronDown)).font(CupertinoFont.font(13)).foregroundStyle(AureaColors.muted)
                            .rotationEffect(.degrees(open ? 180 : 0)).frame(width: 24, height: 24).padding(.leading, 6)
                    }
                    .padding(.leading, 14).padding(.trailing, 10)
                    .frame(minHeight: 52)
                    .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 14))
                    .overlay(RoundedRectangle(cornerRadius: 14).stroke(open ? AureaColors.accent.opacity(0.55) : AureaColors.border, lineWidth: 1))
                    .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle())
                .accessibilityLabel(title)
                .accessibilityValue(current.label)
                .accessibilityHint(AureaText.t("mat3d_picker_hint"))
                .accessibilityIdentifier(tag)
                if open {
                    VStack(spacing: 0) {
                        // O fio do rascunho: liga a linha ao cartão, sob o ▾.
                        HStack { Spacer(); Rectangle().fill(AureaColors.accent.opacity(0.55)).frame(width: 1.5, height: 10).padding(.trailing, 33) }
                        ScrollView(.vertical, showsIndicators: false) {
                            VStack(spacing: 2) {
                                ForEach(options) { option in optionRow(option, on: option.id == current.id) }
                            }.padding(6)
                        }
                        .frame(maxHeight: min(300, CGFloat(options.count) * 50 + 12))
                        .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 16))
                        .overlay(RoundedRectangle(cornerRadius: 16).stroke(AureaColors.border, lineWidth: 1))
                        .accessibilityIdentifier("\(tag).card")
                    }
                    .transition(.opacity.combined(with: .move(edge: .top)))
                }
            }
            .padding(.top, 8).padding(.bottom, 4)
        }
    }

    private func optionRow(_ option: MaterialOption, on: Bool) -> some View {
        Button {
            withAnimation(reduceMotion ? nil : .easeOut(duration: 0.14)) { open = false }
            if !on { onPick(option.id) }
        } label: {
            HStack(spacing: 12) {
                MaterialBallView(image: option.image, fallback: option.fallback, size: 30)
                Text(option.label).font(.aurea(size: 14, weight: on ? .bold : .medium))
                    .foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
                if on {
                    Text(String(CupertinoGlyph.CheckmarkAlt)).font(CupertinoFont.font(14)).foregroundStyle(AureaColors.accent)
                        .accessibilityHidden(true)
                }
            }
            .padding(.horizontal, 10)
            .frame(minHeight: 48)
            .background(on ? AureaColors.accentDim : Color.clear, in: RoundedRectangle(cornerRadius: 11))
            .overlay {
                if on {
                    RoundedRectangle(cornerRadius: 11).strokeBorder(AureaColors.accent, style: StrokeStyle(lineWidth: 1.2, dash: [5, 4]))
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(option.label)
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier(option.tag)
    }
}

/// Linha que abre outra tela (ícone, nome e ›), 52 pt — a "PBR", o "Ambiente 3D".
/// Par do Android: `NavRow3D` (MaterialPicker.kt).
struct NavRow3D: View {
    let glyph: Character
    let title: String
    var detail: String? = nil
    let id: String
    let action: () -> Void
    @Environment(\.amParams) private var am
    var body: some View {
        if am { AmNavRow(glyph: glyph, label: title, tag: id, value: detail, action: action) } else { classic }
    }
    private var classic: some View {
        Button(action: action) {
            HStack(spacing: 12) {
                Text(String(glyph)).font(CupertinoFont.font(18)).foregroundStyle(AureaColors.accent).accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 2) {
                    Text(title).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1)
                    if let detail { Text(detail).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).lineLimit(2) }
                }.frame(maxWidth: .infinity, alignment: .leading)
                Text(String(CupertinoGlyph.ChevronRight)).font(CupertinoFont.font(13)).foregroundStyle(AureaColors.muted).accessibilityHidden(true)
            }
            .padding(.horizontal, 14).padding(.vertical, 8)
            .frame(minHeight: 52)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 14))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .padding(.vertical, 4)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(id)
    }
}

// =============================================================================
// 18/12/2026 — ESTILO DOS PAINÉIS 3D ("é pra refazer tudo em cor, light, materials…
// TUDO"). Par do Android: Panel3DStyle.kt.
// =============================================================================

/// As abas do painel 3D num controle segmentado, todas dividindo a largura. Até 4: ícone e
/// nome lado a lado (44 pt). Mais que isso (Ambiente 3D): ícone em cima, nome embaixo (54 pt).
/// Par do Android `Segmented3DTabs`.
struct Segmented3DTabs: View {
    let tabs: [PanelIconTab]
    let selected: Int
    let group: String
    let onSelect: (Int) -> Void
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private var stacked: Bool { tabs.count > 4 }

    var body: some View {
        HStack(spacing: 2) {
            ForEach(Array(tabs.enumerated()), id: \.offset) { item in
                let on = item.offset == selected
                Button {
                    withAnimation(reduceMotion ? nil : .easeOut(duration: 0.18)) { onSelect(item.offset) }
                } label: {
                    cell(item.element, on: on)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .background(on ? AureaColors.accentDim : Color.clear, in: RoundedRectangle(cornerRadius: 9))
                        .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle())
                .accessibilityLabel(item.element.label)
                .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
                .accessibilityIdentifier(item.element.id)
            }
        }
        .padding(3)
        .frame(height: stacked ? 54 : 44)
        .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        .padding(.horizontal, 10).padding(.vertical, 6)
        .accessibilityElement(children: .contain)
        .accessibilityLabel(group)
    }

    @ViewBuilder private func cell(_ tab: PanelIconTab, on: Bool) -> some View {
        let tint = on ? AureaColors.accent : AureaColors.muted
        let label = Text(tab.label).font(.aurea(size: stacked ? 10.5 : 13, weight: on ? .bold : .medium))
            .foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1).minimumScaleFactor(0.8)
        if stacked {
            VStack(spacing: 3) { CupertinoGlyph.text(tab.glyph, size: 16, color: tint); label }.padding(.horizontal, 2)
        } else {
            HStack(spacing: 6) { CupertinoGlyph.text(tab.glyph, size: 15, color: tint); label }.padding(.horizontal, 8)
        }
    }
}

/// A amostra de cor do 3D: o código (#RRGGBB) e a bola de 28 pt. Par do Android `ColorLine3D`.
struct ColorDot3D: View {
    let rgba: [Float]
    private func channel(_ i: Int) -> Float { rgba.indices.contains(i) ? rgba[i] : 0 }
    private var hex: String {
        func c(_ i: Int) -> Int { Int((max(0, min(1, channel(i))) * 255).rounded()) }
        return String(format: "#%02X%02X%02X", c(0), c(1), c(2))
    }
    var body: some View {
        HStack(spacing: 10) {
            Text(hex).font(.aurea(size: 12.5).monospacedDigit()).foregroundStyle(AureaColors.muted)
                .environment(\.layoutDirection, .leftToRight)
            Circle().fill(AureaColorSpace.color([channel(0), channel(1), channel(2), 1]))
                .frame(width: 28, height: 28)
                .overlay(Circle().stroke(Color.white.opacity(0.22), lineWidth: 1))
        }
        .frame(minHeight: 44)
        .accessibilityValue(hex)
    }
}

/// Escolha curta dentro de uma linha (alinhamento, segmentos do chanfro): pílula com as
/// opções lado a lado, a acesa em destaque. Par do Android `Segment3D`.
struct Segment3D: View {
    let options: [String]
    let selected: Int
    let id: String
    let onPick: (Int) -> Void
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        HStack(spacing: 2) {
            ForEach(Array(options.enumerated()), id: \.offset) { item in
                let on = item.offset == selected
                Button {
                    withAnimation(reduceMotion ? nil : .easeOut(duration: 0.18)) { onPick(item.offset) }
                } label: {
                    Text(item.element).font(.aurea(size: 13, weight: on ? .bold : .medium))
                        .foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                        .padding(.horizontal, 10).frame(minWidth: 40, maxHeight: .infinity)
                        .background(on ? AureaColors.accentDim : Color.clear, in: RoundedRectangle(cornerRadius: 8))
                        .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
                .accessibilityIdentifier("\(id).\(item.offset)")
            }
        }
        .padding(3)
        .frame(height: 40)
        .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
        .fixedSize(horizontal: true, vertical: false)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(id)
    }
}

/// Linha "rótulo à esquerda, escolha à direita" do 3D (52 pt). Par do Android `ChoiceLine3D`.
struct ChoiceLine3D<Content: View>: View {
    let title: String
    @ViewBuilder let content: () -> Content
    var body: some View {
        HStack(spacing: 8) {
            Text(title).font(.aurea(size: 14, weight: .medium)).foregroundStyle(AureaColors.text).lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
            content()
        }
        .frame(minHeight: 52)
    }
}

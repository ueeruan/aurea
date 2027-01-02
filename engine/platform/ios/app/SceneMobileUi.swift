// CENA 3D NO CELULAR (01/01/2027, desenho aprovado pelo dono). A mesma ordem da tela de
// composição: nome do objeto em cima, prévia, play, timeline e UM painel embaixo. Nada de
// caixa: o escolhido é texto claro com a bolinha da marca. Par do Android: SceneMobileUi.kt.
import SwiftUI

enum SceneDims {
    static let header: CGFloat = 54
    static let transport: CGFloat = 48
    static let tabs: CGFloat = 46
    static let axis: CGFloat = 42
    static let tools: CGFloat = 62
    static let addHead: CGFloat = 62
    static let lane: CGFloat = 36
    static let ruler: CGFloat = 24
}

/// Alto da folha de baixo: dois cantos bem redondos, sem contorno.
let scenePanelShape = AureaLeaf(topLeft: 24, topRight: 24, bottomRight: 0, bottomLeft: 0)
/// A folha dos botões cheios da cena (o mesmo recorte do play).
let sceneLeafShape = AureaLeaf(topLeft: 18, topRight: 6, bottomRight: 18, bottomLeft: 6)

func sceneColor(_ argb: UInt32) -> Color {
    Color(.sRGB, red: Double((argb >> 16) & 0xFF) / 255, green: Double((argb >> 8) & 0xFF) / 255,
          blue: Double(argb & 0xFF) / 255, opacity: Double((argb >> 24) & 0xFF) / 255)
}

/// "mm:ss:qq" do quadro.
func sceneClock(_ frame: Int, _ fps: Double) -> String {
    let safe: Double = max(1, fps)
    let at: Int = max(0, frame)
    let seconds: Int = Int(Double(at) / safe)
    let first: Int = Int((Double(seconds) * safe).rounded(.up))
    return String(format: "%02d:%02d:%02d", locale: Locale(identifier: "en_US_POSIX"), seconds / 60, seconds % 60, max(0, at - first))
}

/// Um ícone solto: sem caixa; ligado, fica na cor da marca.
struct SceneIcon: View {
    let glyph: Character
    let label: String
    let tag: String
    var selected = false
    var enabled = true
    var size: CGFloat = 21
    var fills = false
    let action: () -> Void

    var body: some View {
        let ink: Color = !enabled ? AureaColors.disabled : selected ? AureaSkin.brand : AureaColors.text
        return Button(action: action) {
            CupertinoGlyph.text(glyph, size: size, color: ink)
                .frame(minWidth: 46, maxWidth: fills ? .infinity : 46, minHeight: 46)
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(!enabled)
        .accessibilityLabel(label)
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
}

/// Uma palavra que escolhe: clara com a bolinha embaixo quando é a da vez.
struct SceneWord: View {
    let label: String
    let on: Bool
    let tag: String
    /// Sobre a cena a palavra apagada continua branca: o cinza some num fundo claro.
    var overScene = false
    var enabled = true
    var size: CGFloat = 15
    var hint = ""
    let action: () -> Void

    var body: some View {
        let ink: Color = overScene ? Color.white.opacity(on ? 1 : 0.72) : minInk(on)
        return Button(action: action) {
            VStack(spacing: 3) {
                Text(label).font(minFont(on, size)).foregroundStyle(ink).lineLimit(1).fixedSize()
                    .shadow(color: Color.black.opacity(overScene ? 0.8 : 0), radius: 2)
                    .padding(.top, MinDims.dot + 3)
                MinDot(on: on)
            }
            .padding(.horizontal, 11)
            .frame(minWidth: 48).frame(height: SceneDims.tabs)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.4)
        .accessibilityLabel(label)
        .accessibilityHint(hint)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
}

// --- Em cima da prévia ---------------------------------------------------------------

/// "Livre · Câmera", soltos sobre a cena.
@MainActor struct SceneViewTabs: View {
    @EnvironmentObject private var model: AureaModel
    let enabled: Bool
    var body: some View {
        let camera: Bool = model.sceneCameraView
        return HStack(spacing: 0) {
            SceneWord(label: AureaText.t("scene_view_free"), on: !camera, tag: "scene.viewport.free", overScene: true, enabled: enabled, size: 14) {
                if camera { model.toggleSceneCameraView() }
            }
            SceneWord(label: AureaText.t("scene_view_camera"), on: camera, tag: "scene.viewport.camera", overScene: true, enabled: enabled, size: 14) {
                if !camera { model.toggleSceneCameraView() }
            }
        }
    }
}

/// A bússola: três fios brancos com a letra na ponta.
struct SceneCompass: View {
    let yaw: Float
    let pitch: Float

    struct Axis {
        let name: String
        let dir: CGPoint
        let depth: CGFloat
    }

    /// Os eixos do mundo na tela pela base da câmera de órbita do motor (Renderer.cpp).
    /// Y do AUREA desce. Par: `sceneCompassAxes` (Kotlin).
    static func axes(yaw: Float, pitch: Float) -> [Axis] {
        let a: CGFloat = CGFloat(yaw) * .pi / 180
        let b: CGFloat = CGFloat(pitch) * .pi / 180
        let zx: CGFloat = -sin(a) * cos(b)
        let zy: CGFloat = sin(b)
        let zz: CGFloat = cos(a) * cos(b)
        let flat: CGFloat = max(hypot(zz, zx), 0.00001)
        let xx: CGFloat = zz / flat
        let xz: CGFloat = -zx / flat
        return [
            Axis(name: "X", dir: CGPoint(x: xx, y: zy * xz), depth: zx),
            Axis(name: "Y", dir: CGPoint(x: 0, y: zz * xx - zx * xz), depth: zy),
            Axis(name: "Z", dir: CGPoint(x: xz, y: -zy * xx), depth: zz),
        ]
    }

    var body: some View {
        let axes: [Axis] = Self.axes(yaw: yaw, pitch: pitch).sorted { $0.depth > $1.depth }
        return Canvas { ctx, size in
            let center = CGPoint(x: size.width / 2, y: size.height / 2)
            let reach: CGFloat = 15
            for axis in axes {
                let fade: Double = Double(min(1, max(0, axis.depth))) * 0.3
                let ink: Color = Color.white.opacity(0.95 - fade)
                let tip = CGPoint(x: center.x + axis.dir.x * reach, y: center.y + axis.dir.y * reach)
                var line = Path()
                line.move(to: center)
                line.addLine(to: tip)
                ctx.stroke(line, with: .color(Color.black.opacity(0.28)), style: StrokeStyle(lineWidth: 3.4, lineCap: .round))
                ctx.stroke(line, with: .color(ink), style: StrokeStyle(lineWidth: 1.5, lineCap: .round))
                let length: CGFloat = hypot(axis.dir.x, axis.dir.y)
                // Um eixo apontado para quem olha não tem direção na tela: a letra sai do centro.
                let away: CGPoint = length > 0.2 ? CGPoint(x: axis.dir.x / length, y: axis.dir.y / length) : CGPoint(x: -0.7, y: 0.7)
                let letter = Text(axis.name).font(.system(size: 9.5, weight: .bold)).foregroundColor(ink)
                ctx.draw(letter, at: CGPoint(x: tip.x + away.x * 7.5, y: tip.y + away.y * 7.5), anchor: .center)
            }
        }
        .frame(width: 58, height: 58)
        .contentShape(Rectangle())
    }
}

// --- Painel de baixo ---------------------------------------------------------------------

/// Uma ferramenta da fileira: ícone solto e nome embaixo. `wrap` embrulha a face num menu próprio.
struct SceneTool: Identifiable {
    let id: String
    let glyph: Character
    let label: String
    let locked: Bool
    let wrap: ((SceneToolFace) -> AnyView)?
    let action: () -> Void

    init(id: String, glyph: Character, label: String, locked: Bool = false, action: @escaping () -> Void) {
        self.id = id; self.glyph = glyph; self.label = label; self.locked = locked
        self.wrap = nil; self.action = action
    }
    init(id: String, glyph: Character, label: String, wrap: @escaping (SceneToolFace) -> AnyView) {
        self.id = id; self.glyph = glyph; self.label = label; self.locked = false
        self.wrap = wrap; self.action = {}
    }
}

struct SceneToolFace: View {
    let glyph: Character
    let label: String
    let locked: Bool
    var body: some View {
        VStack(spacing: 5) {
            CupertinoGlyph.text(glyph, size: 24, color: AureaColors.text)
                .overlay(alignment: .topTrailing) { if locked { HyperLockBadge().offset(x: 14, y: -6) } }
            Text(label).font(.aurea(size: 11.5)).foregroundStyle(AureaColors.text)
                .lineLimit(1).truncationMode(.tail).padding(.horizontal, 3)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .contentShape(Rectangle())
    }
}

/// As ferramentas dividem a largura; passando de cinco, a fileira corre e a última aparece pela metade.
struct SceneToolRow: View {
    let tools: [SceneTool]
    var body: some View {
        GeometryReader { geo in
            let count: CGFloat = CGFloat(max(1, tools.count))
            let cell: CGFloat = max(58, tools.count <= 5 ? geo.size.width / count : geo.size.width / 5.5)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 0) {
                    ForEach(tools) { tool in face(tool).frame(width: cell, height: SceneDims.tools) }
                }
            }
        }
        .frame(height: SceneDims.tools)
    }

    @ViewBuilder private func face(_ tool: SceneTool) -> some View {
        let look = SceneToolFace(glyph: tool.glyph, label: tool.label, locked: tool.locked)
        if let wrap = tool.wrap {
            wrap(look)
        } else {
            Button(action: tool.action) { look }
                .buttonStyle(AureaPressStyle())
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(tool.label)
                .accessibilityAddTraits(.isButton)
                .accessibilityIdentifier(tool.id)
        }
    }
}

/// Nada escolhido: o que dá para pôr na cena.
struct SceneAddPanel: View {
    let tools: [SceneTool]
    let wide: Bool
    let onAdd: () -> Void

    var body: some View {
        if wide {
            HStack(spacing: 0) {
                head.frame(maxWidth: .infinity, alignment: .leading)
                SceneToolRow(tools: tools).frame(maxWidth: .infinity)
            }.padding(.vertical, 4)
        } else {
            VStack(spacing: 0) { head; SceneToolRow(tools: tools) }.padding(.top, 8).padding(.bottom, 6)
        }
    }

    private var head: some View {
        Button(action: onAdd) {
            HStack(spacing: 14) {
                CupertinoGlyph.text(CupertinoGlyph.Plus, size: 24, color: .white)
                    .frame(width: 46, height: 46)
                    .background { sceneLeafShape.fill(AureaSkin.play) }
                VStack(alignment: .leading, spacing: 2) {
                    Text(AureaText.t("scene_add_title")).font(.aurea(size: 15.5, weight: .bold)).foregroundStyle(AureaColors.text).lineLimit(1)
                    Text(AureaText.t("scene_add_hint")).font(.aurea(size: 12.5)).foregroundStyle(AureaColors.muted)
                        .lineLimit(2).multilineTextAlignment(.leading)
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16).frame(height: SceneDims.addHead).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.98))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("scene_add_title"))
        .accessibilityHint(AureaText.t("scene_add_hint"))
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier("scene.add")
    }
}

/// Objeto escolhido: Mover · Girar · Escala, os três eixos na régua do AUREA e as ferramentas.
/// Na pose do esqueleto as abas valem para o osso; com a timeline aberta os eixos dão lugar a ela.
@MainActor struct SceneObjectPanel: View {
    @EnvironmentObject private var model: AureaModel
    let tools: [SceneTool]
    let wide: Bool
    let showAxes: Bool
    let onDeselect: () -> Void

    private var pose: Bool { model.rigPoseActive }
    private var current: Int { pose ? (model.poseMove ? 0 : 1) : model.gizmoTool }
    private var idle: Bool { model.sceneSelectOnly || (pose && model.poseIk) }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 0) {
                        tab(0, "gizmo_tool_move", "scene.tool.move")
                        tab(1, "gizmo_tool_rotate", "scene.tool.rotate")
                        if !pose { tab(2, "gizmo_tool_scale", "scene.tool.scale") }
                    }
                }
                if wide { SceneToolRow(tools: tools) }
                SceneIcon(glyph: CupertinoGlyph.Xmark, label: AureaText.t("scene_deselect"), tag: "scene.dock.back", size: 15, action: onDeselect)
            }.padding(.leading, 6).padding(.trailing, 2)
            if showAxes && !pose { SceneAxes(wide: wide) }
            if !wide { SceneToolRow(tools: tools) }
        }.padding(.top, 2).padding(.bottom, 6)
    }

    private func tab(_ tool: Int, _ key: String, _ tag: String) -> some View {
        SceneWord(label: AureaText.t(key), on: !idle && current == tool, tag: tag, hint: GizmoOverlay.hint(model, tool: tool)) {
            if pose { model.choosePoseTool(tool == 0 ? AureaModel.poseToolMove : AureaModel.poseToolRotate) }
            else { model.chooseSceneTool(tool) }
        }
    }
}

/// O que uma aba do painel mexe: trilha do X, unidade, casas, passo da régua e limites.
private struct SceneAxisSpec {
    let property: UInt32
    let key: String
    let title: String
    let unit: String
    let decimals: Int
    let perPoint: Float
    let limit: Float

    static func of(_ tool: Int) -> SceneAxisSpec {
        switch tool {
        case 1: return SceneAxisSpec(property: 6, key: "rotation", title: "s3d_rotation", unit: "°", decimals: 0, perPoint: 0.2, limit: 36000)
        case 2: return SceneAxisSpec(property: 3, key: "scale", title: "s3d_scale", unit: "", decimals: 2, perPoint: 0.004, limit: 100)
        default: return SceneAxisSpec(property: 0, key: "position", title: "s3d_position", unit: "", decimals: 0, perPoint: 0.4, limit: 100000)
        }
    }
}

@MainActor private struct SceneAxes: View {
    @EnvironmentObject private var model: AureaModel
    let wide: Bool

    var body: some View {
        let spec = SceneAxisSpec.of(model.gizmoTool)
        let values: [Float] = (model.detail[spec.key] as? [NSNumber] ?? []).map(\.floatValue)
        let layout = wide ? AnyLayout(HStackLayout(spacing: 0)) : AnyLayout(VStackLayout(spacing: 0))
        return layout {
            ForEach(0..<3, id: \.self) { axis in
                line(spec, axis, axis < values.count ? values[axis] : 0)
            }
        }
        // Outro objeto ou outra aba = outra régua: um arrasto no meio não passa de um para o outro.
        .id("\(model.primarySelection ?? -1):\(model.gizmoTool)")
        .environment(\.layoutDirection, .leftToRight)
        .environment(\.aureaMin, true)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("scene.transform.panel")
    }

    private func line(_ spec: SceneAxisSpec, _ axis: Int, _ value: Float) -> some View {
        let letter: String = ["X", "Y", "Z"][axis]
        let title: String = AureaText.t(spec.title) + " " + letter
        let text: String = comUnidade(numeroPtBr(value, casas: spec.decimals), spec.unit)
        let layer: Int64? = model.primarySelection
        let property: UInt32 = spec.property + UInt32(axis)
        let enabled: Bool = model.selectedLayer?.locked == false
        return HStack(spacing: 0) {
            Text(letter).font(.aurea(size: 14, weight: .bold)).foregroundStyle(AureaColors.text).frame(width: 22, alignment: .leading)
                .accessibilityHidden(true)
            MinRuler(label: title, value: value, unitsPerPoint: spec.perPoint, range: -spec.limit...spec.limit, decimals: spec.decimals,
                     text: text, enabled: enabled, identifier: "scene.transform.ruler.\(axis)",
                     onBegin: { model.beginGesture(title) },
                     onValue: { amount in
                         guard let layer, model.primarySelection == layer else { return }
                         model.setTransform(property, value: amount, layer: layer)
                     },
                     onEnd: { model.endGesture() })
                .frame(height: 32)
            Button { type(title, spec, property, value) } label: {
                Text(text).font(.aurea(size: 15, weight: .semibold).monospacedDigit()).foregroundStyle(AureaColors.text)
                    .lineLimit(1).minimumScaleFactor(0.7)
                    .padding(.trailing, 10)
                    .frame(width: 74, height: SceneDims.axis, alignment: .trailing).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.96))
            .accessibilityLabel(title).accessibilityValue(text)
            .accessibilityIdentifier("scene.transform.\(axis)")
        }
        .padding(.leading, 18).padding(.trailing, 8).frame(height: SceneDims.axis)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.45)
    }

    /// O teclado só grava no objeto, na composição e no projeto em que foi aberto.
    private func type(_ title: String, _ spec: SceneAxisSpec, _ property: UInt32, _ value: Float) {
        guard let id = model.primarySelection else { return }
        let project = model.projectGeneration
        let composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        model.numericKeypad = KeypadRequest(title: title, value: value, unit: spec.unit, min: -spec.limit, max: spec.limit,
                                            decimals: spec.decimals) { amount in
            guard model.projectGeneration == project, model.primarySelection == id,
                  (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition else { return }
            model.setTransform(property, value: amount, layer: id)
        }
    }
}

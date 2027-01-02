import SwiftUI

// =============================================================================
// FERRAMENTAS DE CENA 3D (22/12/2026): Deformar 3D, Repetidor 3D, Espalhar na superfície, Queda
// com física e, na câmera, Movimento de câmera. São efeitos do motor lidos pela cena 3D
// (engine/src/effects/builtin/Scene3DToolEffects.cpp): os parâmetros, o ◆, as predefinições e o
// desfazer são os do painel Efeitos. Aqui só fica a porta de entrada.
// Par do Android: Scene3DTools.kt, com os mesmos ids.
// =============================================================================

enum SceneTool3D {
    static let deform = "aurea.3d.deform"
    static let repeater = "aurea.3d.replicator"
    static let scatter = "aurea.3d.scatter_surface"
    static let physics = "aurea.3d.physics"
    static let force = "aurea.3d.force_field"
    static let cameraMotion = "aurea.camera.motion"
}

extension AureaModel {
    /// Abre os controles do efeito `key` na camada: o que já existe ou, sem ele (ou com `another`), um novo.
    func openSceneTool(_ key: String, layer: Int64, another: Bool = false) {
        let type = fxEffectTypeId(key)
        if !another && effects.contains(where: { $0.typeId == type }) {
            pendingEffectFocus = EffectFocusRequest(layer: layer, type: type, previous: [])
        } else {
            addEffectAndFocus(type, layer: layer)
        }
        openPanel(.effects)
    }
}

/// O texto do preset destas ferramentas pelo id estável do motor. Par de `sceneToolPresetLabel` (Android).
func sceneToolPresetKey(_ pid: String) -> String? {
    switch pid {
    case "deform_twist", "deform_arc", "deform_ring", "deform_tip", "deform_flag", "deform_jelly", "deform_ball",
         "physics_fall", "physics_rubber", "physics_burst", "physics_build",
         "force_magnet", "force_orbit", "force_repel", "force_galaxy",
         "camera_hand", "camera_action", "camera_orbit":
        return "fxp_" + pid
    case "copies_sphere", "copies_spiral", "copies_cube", "copies_rise": return pid
    default: return nil
    }
}

/// O cartão do objeto 3D (forma, texto e modelo).
struct Scene3DToolsCard: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.amParams) private var am
    private let layerId: Int64
    private let beforeAction: () -> Void
    init(layerId: Int64, beforeAction: @escaping () -> Void = {}) { self.layerId = layerId; self.beforeAction = beforeAction }

    private struct Tool: Identifiable {
        let id: String
        let name: String
        let detail: String
        var tag: String { "panel3d.fx." + id.replacingOccurrences(of: "aurea.3d.", with: "") }
    }
    private static let tools = [
        Tool(id: SceneTool3D.deform, name: "fx3d_name_deform", detail: "fx3d_desc_deform"),
        Tool(id: SceneTool3D.repeater, name: "fx_model_repeat", detail: "fx_model_repeat_desc"),
        Tool(id: SceneTool3D.scatter, name: "fx3d_name_scatter", detail: "fx3d_desc_scatter"),
        Tool(id: SceneTool3D.physics, name: "fx3d_name_physics", detail: "fx3d_desc_physics"),
        Tool(id: SceneTool3D.force, name: "fx3d_name_force", detail: "fx3d_desc_force"),
    ]
    private func used(_ key: String) -> Int {
        let type = fxEffectTypeId(key)
        return model.effects.filter { $0.typeId == type }.count
    }
    private func open(_ key: String, another: Bool = false) {
        beforeAction()
        model.openSceneTool(key, layer: layerId, another: another)
    }

    var body: some View {
        if am { AnyView(cards) } else { AnyView(classic) }
    }
    private var cards: some View {
        AmCard(AureaText.t("s3t_title"), id: "panel3d.tools") {
            ForEach(Self.tools) { tool in
                let count = used(tool.id)
                AmNavRow(label: AureaText.t(tool.name), tag: tool.tag, value: count > 0 ? "\(count)" : nil) { open(tool.id) }
                if tool.id == SceneTool3D.deform && count > 0 {
                    AmNavRow(glyph: CupertinoGlyph.Plus, label: AureaText.t("s3t_deform_more"), tag: "panel3d.fx.deform.more",
                             chevron: false) { open(tool.id, another: true) }
                }
            }
        }
    }
    private var classic: some View {
        VStack(alignment: .leading, spacing: 6) {
            ForEach(Self.tools) { tool in row(tool.name, tool.detail, tool.tag) { open(tool.id) } }
            if used(SceneTool3D.deform) > 0 {
                row("s3t_deform_more", nil, "panel3d.fx.deform.more") { open(SceneTool3D.deform, another: true) }
            }
        }
        .padding(.top, 6)
    }
    private func row(_ name: String, _ detail: String?, _ tag: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(alignment: .leading, spacing: 2) {
                Text(AureaText.t(name)).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
                if let detail {
                    Text(AureaText.t(detail)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).lineLimit(2)
                }
            }
            .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
            .padding(.horizontal, 14).padding(.vertical, 8)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 14))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityIdentifier(tag)
    }
}

/// A linha da câmera (aba Visão): tremor, órbita, zoom de vertigem e foco automático.
struct CameraMotionRow: View {
    @EnvironmentObject private var model: AureaModel
    let layerId: Int64
    var body: some View {
        let type = fxEffectTypeId(SceneTool3D.cameraMotion)
        PanelItemRow(glyph: CupertinoGlyph.Videocam, title: AureaText.t("fx3d_name_camera_motion"), tag: "camera.motion",
                     on: model.effects.contains(where: { $0.typeId == type }),
                     chevron: true) { model.openSceneTool(SceneTool3D.cameraMotion, layer: layerId) }
    }
}

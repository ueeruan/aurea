// =============================================================================
//  Aurea / platform / ios / app / CutState.swift
//
//  AUREACUT · só estado de tela: nada aqui vai para o projeto. Par do
//  cut/CutState.kt.
// =============================================================================
import SwiftUI

/// O que ocupa a parte de baixo no lugar da barra de ferramentas.
enum CutPanel: Equatable, Hashable {
    /// `replace` != nil = trocar a mídia desse clipe.
    case media(overlay: Bool, replace: Int64? = nil), audio, voice, text(tab: Int), stickers, captions, ratio, background, project
    case speed, volume, animation, mask, transform, blend, shapeColor
    /// Catálogo; `clip` = o efeito entra no clipe escolhido, senão numa camada de efeito sobre o vídeo.
    case effects(clip: Bool, sound: Bool = false)
    /// Os controles de um efeito que já está na camada escolhida; `title` troca o nome dele. `idle` = a marca de desfazer
    /// de logo depois de criado, para o efeito que sozinho não faz nada (recorte): sair sem mexer tira ele.
    case effectControls(effectId: Int, title: String? = nil, idle: Int64 = -1)
    case filters(clip: Bool), adjust(clip: Bool), transition(outgoing: Int64, incoming: Int64)
}

/// O clipe levantado: a vista e o dedo de quando ele saiu do lugar, e onde o dedo está.
struct CutLift {
    let clip: CutClip
    let view0: Double
    let from: CGPoint
    var at: CGPoint
}

@MainActor final class CutTrackView: ObservableObject {
    /// Pontos por segundo: não muda com o fps do projeto.
    @Published var zoom: CGFloat = 64
    /// A vista presa num quadro enquanto a pessoa apara ou arrasta (nil = segue o cabeçote).
    @Published var hold: Double?
    @Published var scrollY: CGFloat = 0
    @Published var lift: CutLift?
    /// Miniaturas que não couberam neste quadro: pede mais um desenho.
    @Published var pulse = 0

    func reset() {
        zoom = 64
        hold = nil
        scrollY = 0
        lift = nil
    }
}

@MainActor final class CutState: ObservableObject {
    /// Um editor por vez: o agente (AureaMCP) abre o painel por aqui.
    static let shared = CutState()

    @Published private(set) var panel: CutPanel?
    private var back: [CutPanel] = []

    @Published var fullscreen = false

    /// A ferramenta na ponta esquerda da barra e o clipe a que essa rolagem pertence (não redesenha nada).
    var dock: String?
    var dockOf: Int64?

    /// A vista da linha do tempo, à parte: quando o dedo anda, só ela redesenha.
    let track = CutTrackView()

    // --- Prévia -----------------------------------------------------------------
    /// Guias de centro acesas durante o arrasto (px da composição; nil = apagada).
    @Published var guideX: CGFloat?
    @Published var guideY: CGFloat?

    func open(_ p: CutPanel) { back.removeAll(); panel = p }
    /// Abre por cima do painel atual: o ✓ volta para ele.
    func push(_ p: CutPanel) { if let panel { back.append(panel) }; panel = p }
    func close() { panel = back.popLast() }
    func closeAll() { back.removeAll(); panel = nil }

    /// Projeto aberto de novo: a tela volta ao começo.
    func reset() {
        closeAll()
        fullscreen = false
        dock = nil
        dockOf = nil
        track.reset()
        guideX = nil
        guideY = nil
    }
}

/// Fecha o painel e o que ele tinha aberto no motor (texto em edição, máscara em edição).
@MainActor func leavePanel(_ model: AureaModel, _ state: CutState) {
    switch state.panel {
    case .text: model.closeTextEdit()
    case .mask: model.cutEndMaskEdit()
    default: break
    }
    state.close()
}

/// O Voltar fecha uma coisa por vez; false = não havia nada do AUREACUT aberto.
@MainActor func cutBack(_ model: AureaModel, _ state: CutState) -> Bool {
    if state.panel != nil { leavePanel(model, state); return true }
    if state.fullscreen { state.fullscreen = false; return true }
    return false
}

/// O painel que o agente (AureaMCP) pediu para mostrar; false = não é um destes.
@MainActor func openCutPanel(_ model: AureaModel, _ state: CutState, _ name: String) -> Bool {
    model.pause()
    let next: CutPanel
    switch name {
    case "media": next = .media(overlay: false)
    case "captions": next = .captions
    case "effects": next = .effects(clip: model.primarySelection != nil)
    case "audio": next = .audio
    case "text":
        guard model.selectedLayer?.kind == 4 else { return false }
        next = .text(tab: 2)
    default: return false
    }
    state.open(next)
    return true
}

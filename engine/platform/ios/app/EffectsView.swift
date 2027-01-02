// Port of EffectsPanel.kt. Project data stays in the core.
//
// Omega 0.3.2 (área 07): o painel de efeitos no formato da referência, dentro da
// moldura comum (`PanelFrame`, coluna ‹ ◆± Curva = ⋯):
//  - P0-2 LISTA de linhas de 37 (seta · nome · selo · 👁 · ≡), as ferramentas-
//    efeito (Máscara, Rastreio, Legendas) no mesmo formato antes dos efeitos e o
//    "+ Adicionar efeito" no fim. Toque longo arrasta para reordenar; deslizar
//    para a esquerda apaga (com "Desfazer"). A lista nasce FECHADA.
//  - P0-3 CONTROLES de UM efeito sobrepostos à lista, nascendo da linha tocada
//    (recorte + deslocamento em 200 ms); tocar no cabeçalho fecha.
//  - P0-4 LINHAS com as medidas da referência (slider, régua, ponto, XYZ,
//    orientação, interruptor, escolha segmentada/suspensa, cor, seção, dica).
//  - P0-5 MENUS ancorados: ⋮ do efeito e ⋯ da lista.
//  - P1-1..P1-5 régua com arremesso, parâmetro ativo no preview, eixos, seções e
//    habilitação do motor, rolagem até a linha depois do ◆±.
// Mesmos ids e mesmo comportamento do EffectsPanel.kt / EffectParamRows.kt.
import SwiftUI
import UIKit
import UIKit.UIGestureRecognizerSubclass
import UniformTypeIdentifiers

@MainActor
struct EffectsView: View {
    var focusedType: UInt32? = nil
    var embedded = false
    /// Fluxo novo: as abas do painel que hospeda este (o Céu da nuvem) e a faixa no alto do conteúdo.
    var hostTabs: [PanelTab] = []
    var hostTab: String? = nil
    var onHostTab: (String) -> Void = { _ in }
    var hostHead: AnyView? = nil
    @EnvironmentObject private var model: AureaModel
    @StateObject private var prefs = FxEffectPrefs()
    @ObservedObject private var puppet = PuppetStageState.shared
    @ObservedObject private var pointStage = EffectPointStageState.shared
    @State private var maskCount = 0
    @State private var hasMatte = false
    @State private var captionCount = 0
    @State private var about: EffectCatalogItem?
    @State private var pendingPick: UInt32?
    /// Arquivo de projeto de efeitos escolhido (DocumentImportPicker; o `.fileImporter`
    /// daqui ficava sob o da raiz do editor e não abria).
    @State private var amPick: URL?
    @State private var importTask: Task<Void, Never>?
    /// O efeito com os controles abertos (nil = a lista).
    @State private var openId: UInt32?
    @State private var loadedLayer: Int64?
    @State private var timelineEditorOwner = UUID()
    @State private var selected: EffectParamSelection?
    /// "Avançado" aberto, por efeito (estado local; nasce recolhido).
    @State private var advancedOpen: Set<UInt32> = []
    @State private var expressionLooks: [UInt32: ExpressionLook] = [:]
    /// O 1º efeito da camada, aberto sozinho: um ponto entra ativo com o guia longo.

    // Reordenar (toque longo na linha ou arrasto no ≡).
    @State private var dragId: UInt32?
    @State private var dragOffset: CGFloat = 0
    @State private var dragStart = 0
    @State private var dragOrder: [UInt32]?
    /// 0.3.6 (iOS, rolagem): a linha erguida pelo toque longo. O toque que solta
    /// esse mesmo dedo não abre os controles (com o gesto simultâneo, o toque
    /// simples também chega ao soltar).
    @State private var liftedTap: UInt32?
    @State private var rowFrames: [UInt32: CGRect] = [:]
    /// 0.4.4 (bug #4): as linhas no espaço do CONTEÚDO da lista (não mudam ao rolar),
    /// onde os reconhecedores do UIKit da lista (`FxListGestures`) acham o dedo.
    @State private var rowSlots: [UInt32: CGRect] = [:]
    // Deslizar para apagar: a linha sob o dedo, o deslocamento lógico (negativo =
    // para o início da linha) e o eixo travado (0 indeciso, 1 horizontal, 2 vertical).
    @State private var swipeId: UInt32?
    @State private var swipeOffset: CGFloat = 0
    @State private var swipeAxis = 0
    // A sobreposição dos controles (P0-3).
    @State private var overlayId: UInt32?
    @State private var overlayProgress: CGFloat = 0
    @State private var overlayFrom: CGFloat = 0
    @State private var overlayToken = 0
    @State private var effectMenuOpen = false
    // P1-5: depois do ◆±, o corpo rola até a linha do parâmetro.
    @State private var scrollParam: UInt32?
    @State private var scrollToken = 0
    @Environment(\.layoutDirection) private var layoutDirection
    /// Sem caixas (31/12/2026): a fileira de miniaturas e os ajustes na mesma tela (`minBody`).
    @Environment(\.aureaMin) private var bare
    /// A aba de ajustes aberta (nula = a primeira) e se a fileira já rolou para fora.
    @State private var minPage: String?
    @State private var stripAway = false
    /// O último efeito já abriu sozinho nesta camada; daí em diante quem abre e fecha é a pessoa.
    @State private var landed = false
    @State private var dragLift: CGFloat = 0
    @State private var rowBox = FxTrailRows()

    /// Abrir/fechar: 200 ms, acelera-desacelera (a curva padrão do Android).
    private static let openAnimation = Animation.timingCurve(0.42, 0, 0.58, 1, duration: Double(FxParamMath.OPEN_MS) / 1000)
    /// O espaço do conteúdo da lista (= a sonda `FxListTouchBridge`).
    private static let listContentSpace = "effect-list-content"
    private var gap: CGFloat { FxParamMath.LIST_GAP }
    /// Sem [focusedType] é o painel inteiro; com ele, o editor embutido.
    private var tabbed: Bool { focusedType == nil }
    private var locked: Bool { model.selectedLayer?.locked == true }
    /// Os efeitos que a lista mostra (sem as decorações de Borda e sombra).
    private var shown: [EffectItem] {
        model.effects.filter { focusedType == nil ? fxShownInEffectList($0) : $0.typeId == focusedType }
    }
    private var ordered: [EffectItem] {
        let list = shown
        let byId = Dictionary(list.map { ($0.effectId, $0) }, uniquingKeysWith: { first, _ in first })
        return (dragOrder ?? list.map(\.effectId)).compactMap { byId[$0] }
    }
    private var selectedParam: EffectParamItem? {
        guard let selected, selected.effect == openId else { return nil }
        return model.effectParams.first { $0.index == selected.param }
    }
    private var hasAudio: Bool { ((model.detail["audioFlags"] as? NSNumber)?.uint32Value ?? 0) & 4 != 0 }
    private var meshSelected: Bool {
        selected == nil && openId != nil && model.effects.contains { $0.effectId == openId && $0.typeId == fxEffectTypeId("aurea.distort.mesh_warp") }
    }
    /// Fantoche: os pinos são parâmetros ocultos (sem linha), então o losango e a
    /// curva do trilho miram o pino em foco (eixo X da posição dele).
    /// Mesmo contrato do Android (EffectsPanel.kt, puppetKey).
    private var puppetSelection: EffectParamSelection? {
        guard !meshSelected, let layer = model.primarySelection, let effect = openId, puppet.layer == layer,
              puppet.effect >= 0, UInt32(puppet.effect) == effect,
              model.effects.contains(where: { $0.effectId == effect && $0.typeId == PuppetStageState.type }),
              puppet.editing || selected == nil else { return nil }
        // 1.1.6: parâmetro do rig escolhido = o trilho mira o valor dele.
        if puppet.tab == 3 && puppet.param >= 0 {
            return EffectParamSelection(effect: effect, param: UInt32(PuppetRigOp.rigValueParam(puppet.param)), component: 0)
        }
        let pins = model.puppetPins(layer, effect: puppet.effect)
        let active = stride(from: 0, to: pins.count, by: 4).compactMap { index -> Int? in
            guard index + 3 < pins.count, pins[index].isFinite, pins[index] >= 0, pins[index] <= 31 else { return nil }
            let pin = Int(pins[index]); return Float(pin) == pins[index] ? pin : nil
        }
        guard let pin = active.contains(puppet.selected) ? puppet.selected : active.first else { return nil }
        return EffectParamSelection(effect: effect, param: UInt32(PuppetRigOp.pinPositionParam(pin)), component: 0)
    }
    /// O alvo do trilho (◆± e curva): o pino em foco do Fantoche ou o parâmetro escolhido.
    private var railSelection: EffectParamSelection? { puppetSelection ?? selected }
    private var railParam: EffectParamItem? {
        guard let s = railSelection, s.effect == openId else { return nil }
        return model.effectParams.first { $0.index == s.param }
    }
    private var canAnimate: Bool {
        guard openId != nil else { return false }
        if remapEffect != nil {
            guard remapEditing, let layer = model.selectedLayer else { return false }
            return model.localPlayhead >= layer.offsetFrames && model.localPlayhead <= layer.offsetFrames + layer.duration
        }
        return meshSelected || (railParam.map { $0.flags & 1 != 0 && fxComponentCount(Int($0.type)) > 0 } ?? false)
    }
    private var remapEffect: EffectItem? {
        model.effects.first { $0.effectId == openId && $0.typeId == fxEffectTypeId("aurea.time.remap") }
    }
    private var remapEditing: Bool {
        remapEffect?.enabled == true && model.selectedLayer?.locked == false &&
            ((model.detail["timeFlags"] as? NSNumber)?.uint32Value ?? 0) & 4 != 0
    }
    private var railLook: KeyframeLook {
        if remapEffect != nil {
            return selectedTrack.contains { $0.time == model.localPlayhead } ? .keyHere : selectedTrack.isEmpty ? .none : .animated
        }
        if meshSelected, let effect = openId, let layer = model.primarySelection {
            let keys = (model.keysForLayer(layer) ?? []).filter { $0.property == 44 && $0.effectIndex == effect }
            return keys.contains { $0.time == model.localPlayhead } ? .keyHere : keys.isEmpty ? .none : .animated
        }
        guard let selected = railSelection else { return .none }
        return look(effect: selected.effect, param: selected.param)
    }
    private var selectedTrack: [KeyframeItem] {
        if remapEffect != nil, let layer = model.primarySelection {
            return (model.keysForLayer(layer) ?? []).filter { $0.property == 30 }.sorted { $0.time < $1.time }
        }
        guard let selected = railSelection, let layer = model.primarySelection else { return [] }
        return (model.keysForLayer(layer) ?? []).filter { $0.property == 31 && $0.effectIndex == selected.effect && $0.paramIndex == selected.param * 4 + UInt32(selected.component) }.sorted { $0.time < $1.time }
    }
    private var canExpress: Bool {
        guard remapEffect == nil, !meshSelected, let p = railParam else { return false }
        return p.flags & 1 != 0 && fxComponentCount(Int(p.type)) > 0
    }
    private var railExpression: ExpressionLook {
        guard let s = railSelection, s.effect == openId else { return .none }
        return expressionLooks[s.param] ?? .none
    }

    /// A coluna esquerda (moldura comum): ‹ volta; ◆± e Curva miram o parâmetro
    /// escolhido; "=" abre a expressão dele; ⋯ = menu da lista, inativo com os
    /// controles de um efeito abertos (referência: `enableOverflow`).
    private var panelRail: PanelRail {
        var rail = baseRail
        guard bare else { return rail }
        // Sem caixas: o trilho, com o ◆ e a curva do ajuste escolhido, copiar, ⋯ e adicionar; o ⋮
        // da barra de cima vale para todos os efeitos.
        var trail = MinTrail(copy: { copyEntries() })
        if openEffect != nil { trail.more = { effectOptionEntries() } } else if tabbed { trail.more = { listMenuEntries() } }
        if tabbed && !locked { trail.onAdd = { showAdd() } }
        rail.trail = trail
        rail.moreEntries = nil
        if tabbed { rail.moreEntries = { allEffectsEntries() } }
        rail.moreEnabled = true
        return rail
    }
    private var baseRail: PanelRail {
        PanelRail(onBack: { model.panel = .none },
                  keyframeLook: openId != nil ? railLook : .none,
                  onKeyframe: canAnimate ? { keyframeTapped() } : nil,
                  onDeleteAllKeyframes: remapEffect == nil && canAnimate && !meshSelected ? { deleteAllKeys() } : nil,
                  onCurve: (remapEffect != nil ? remapEditing : canAnimate && !meshSelected) ? { openCurve() } : nil,
                  curveReady: selectedTrack.count >= 2,
                  expression: railExpression,
                  onExpression: canExpress ? { openExpression() } : nil,
                  moreEntries: keyNavEnabled ? { keyNavEntries() } : tabbed ? { listMenuEntries() } : nil,
                  moreEnabled: keyNavEnabled || openId == nil)
    }

    /// UI v2 (teste): com um efeito aberto, o ⋯ do trilho leva ao keyframe anterior/seguinte
    /// do parâmetro ativo (par do Android). Na v1 o ⋯ fica apagado.
    private var keyNavEnabled: Bool {
        UiV2.shared.ligada && openId != nil && canAnimate && !meshSelected && remapEffect == nil && railSelection != nil
    }
    private func keyNavEntries() -> [MenuEntry] {
        guard let s = railSelection, let layer = model.primarySelection else { return [] }
        let navigation = model.engine.keyframeNavigation(layer, property: 31, effect: s.effect,
            param: s.param * 4 + UInt32(s.component), compositionFrame: Int64(model.status.playhead))
        let flags = navigation?["flags"]?.uint32Value ?? 0
        return [
            .item(AureaText.t("panel_keyframe_anterior"), enabled: flags & 2 != 0, tag: "effects.key.previous") {
                if let frame = navigation?["previousFrame"]?.int64Value { model.engine.run { $0.pause() }; model.seek(toFrame: frame) }
            },
            .item(AureaText.t("panel_proximo_keyframe"), enabled: flags & 4 != 0, tag: "effects.key.next") {
                if let frame = navigation?["nextFrame"]?.int64Value { model.engine.run { $0.pause() }; model.seek(toFrame: frame) }
            },
        ]
    }

    var body: some View {
        VStack(spacing: 0) {
            // O título da seção ("Efeitos") mora na barra de cima; o editor
            // embutido fora dela (letras do texto 3D) mantém o próprio cabeçalho.
            if !embedded && !tabbed {
                PanelHeader(title: AureaText.t("panel_efeitos"), onBack: { model.panel = .none })
            }
            PanelFrame(rail: panelRail, tabs: hostTabs, selectedTab: hostTab, onTab: onHostTab, scrollContent: false) {
                VStack(spacing: 0) {
                if let hostHead { hostHead }
                if bare {
                    AnyView(minBody)
                } else {
                GeometryReader { geometry in
                    ZStack(alignment: .top) {
                        list
                            .opacity(overlayId == nil ? 1 : 0)
                            .allowsHitTesting(overlayId == nil)
                            .accessibilityHidden(overlayId != nil)
                        if let id = overlayId, let effect = model.effects.first(where: { $0.effectId == id }) {
                            settingsOverlay(effect, height: geometry.size.height)
                                // 0.4.4 (bug #4): fechando (200 ms) os controles ainda estão na
                                // árvore com a altura inteira (o recorte não limita o toque).
                                .allowsHitTesting(openId != nil)
                        }
                    }
                    .frame(width: geometry.size.width, height: geometry.size.height, alignment: .top)
                }
                .background(AureaColors.fxPanel)
                .clipped()
                // 0.4.4 (bug #4): `.clipped()` só recorta o desenho. A linha deslizada
                // (até a largura dela para a esquerda) e os controles deslocados na
                // abertura/fechamento continuavam tocáveis FORA do painel, por cima da
                // coluna ‹ ◆ Curva ⋯ do canto inferior esquerdo. O toque fica no painel.
                .contentShape(Rectangle())
                }
                }
            }
        }
        .onAppear {
            refreshTools()
            enterLayer()
            openPuppetCard()
            model.refreshSelectedLayer()
            refreshExpressions()
            updateTimelineFocus()
            if model.pendingEffectAdd {
                model.pendingEffectAdd = false
                DispatchQueue.main.async { showAdd() }
            }
        }
        .onChange(of: model.primarySelection) { _ in refreshTools(); enterLayer() }
        .onChange(of: selected) { _ in updateTimelineFocus(); followPage() }
        .onChange(of: openId) { _ in minPage = nil; followPage(); updateTimelineFocus(); syncStage() }
        .onChange(of: bare) { on in if on { openFirstMin() } }
        .onChange(of: puppet.layer) { _ in updateTimelineFocus() }
        .onChange(of: puppet.effect) { _ in updateTimelineFocus() }
        .onChange(of: puppet.editing) { _ in updateTimelineFocus() }
        .onChange(of: puppet.selected) { _ in updateTimelineFocus() }
        .onChange(of: puppet.revision) { _ in updateTimelineFocus() }
        .onChange(of: model.effects.map(\.effectId)) { ids in effectsChanged(ids) }
        .onChange(of: model.requestedEffectFocusId) { _ in _ = openRequestedEffect() }
        .task(id: pendingPick) {
            // Render lento não é recusa: depois de 3 s relê o modelo e libera
            // um novo toque (sem isso, dois toques rápidos adicionariam dois).
            guard pendingPick != nil else { return }
            do { try await Task.sleep(nanoseconds: 3_000_000_000) } catch { return }
            model.refreshModel(force: true)
            pendingPick = nil
        }
        .sheet(item: $about) { entry in
            // "Detalhes do efeito" (⋮): a ficha, sem variações (o efeito já está na camada).
            EffectAboutSheet(prefs: prefs, entry: entry).environmentObject(model)
                .presentationDetents([.medium, .large])
        }
        .onChange(of: model.status.modelRevision) { _ in refreshExpressions(); refreshTools(); updateTimelineFocus() }
        .onChange(of: model.status.playhead) { _ in refreshExpressions() }
        // Projeto de efeitos: .xml/.amproj/.zip não têm tipo padrão; o motor reconhece pelo conteúdo.
        .onChange(of: amPick) { picked in
            guard let url = picked else { return }
            amPick = nil
            let target = model.primarySelection
            importTask?.cancel()
            importTask = Task {
                let data = await Task.detached(priority: .userInitiated) { () -> Data? in
                    let scoped = url.startAccessingSecurityScopedResource()
                    defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                    return try? AureaPaths.readImport(url) { readable -> Data? in
                        guard let stream = InputStream(url: readable) else { return nil }
                        stream.open()
                        defer { stream.close() }
                        var result = Data()
                        var buffer = [UInt8](repeating: 0, count: 8192)
                        while true {
                            let count = stream.read(&buffer, maxLength: buffer.count)
                            if count < 0 { return nil }
                            if count == 0 { return result }
                            guard count <= 64 * 1024 * 1024 - result.count else { return nil }
                            result.append(contentsOf: buffer.prefix(count))
                        }
                    }
                }.value
                guard !Task.isCancelled else { return }
                if let data, model.primarySelection == target { model.importAlightMotion(data) }
                else { model.toast = AureaText.t("am_import_failed", AureaText.t("am_import_read_failed")) }
            }
        }
        .onDisappear {
            model.timelineFocus = nil
            closeNow()
            loadedLayer = nil
            importTask?.cancel(); importTask = nil
            finishReorder()
            model.endGesture()
        }
    }

    // =========================================================================
    // Entrar, abrir e fechar
    // =========================================================================

    /// A seleção abre a lista. A ficha exige um pedido explícito de navegação.
    private func enterLayer() {
        guard loadedLayer != model.primarySelection else { return }
        closeNow()
        loadedLayer = model.primarySelection
        landed = false
        advancedOpen = []; expressionLooks = [:]; pendingPick = nil
        if openRequestedEffect() { return }
        if !tabbed {
            if let first = shown.first { open(first.effectId, animated: false) }
            return
        }
        openFirstMin()
    }

    /// Ao chegar na camada o último efeito já vem aberto; o que acabou de entrar também abre.
    private func openFirstMin() {
        guard bare, tabbed, let layer = model.primarySelection else { return }
        let ids = shown.map(\.effectId)
        let seen = model.seenEffectIds[layer]
        model.seenEffectIds[layer] = Set(ids)
        if let seen {
            let added = ids.filter { !seen.contains($0) }
            if added.count == 1, let id = added.first {
                pendingPick = nil
                landed = true
                if openId != id { open(id, animated: false) }
                return
            }
            if !added.isEmpty { pendingPick = nil }
        }
        if let openId, ids.contains(openId) { landed = true; return }
        if openId != nil { closeNow() }
        guard !landed, let last = shown.last(where: { $0.known && !isStageTool($0) }) else { return }
        landed = true
        open(last.effectId, animated: false)
    }

    @discardableResult
    private func openRequestedEffect() -> Bool {
        guard let id = model.requestedEffectFocusId, shown.contains(where: { $0.effectId == id }) else { return false }
        let packed = model.pendingEffectFocus?.curveParam
        model.pendingEffectFocus = nil
        pendingPick = nil
        if let packed {
            selected = EffectParamSelection(effect: id, param: packed / 4, component: Int(packed % 4))
        }
        if openId != id { open(id, animated: false) }
        if let packed {
            let param = packed / 4
            let entryLayout = layout(id)
            if entryLayout.advanced.contains(where: { $0.index == param }) { advancedOpen.insert(id) }
            let closed = fxClosedSection(entryLayout, param: param)
            if closed > 0 { setSectionOpen(id, ordinal: closed, open: true) }
        }
        return true
    }

    /// A pilha mudou: um pedido EXPLÍCITO de outro painel (Texto "+ animador",
    /// Fantoche no palco, busca de comandos) abre o efeito pedido; o efeito aberto
    /// que sumiu volta à lista. O resto é da regra da lista (`revealAdded`).
    private func effectsChanged(_ ids: [UInt32]) {
        if !tabbed {
            let focused = shown.map(\.effectId)
            if openId == nil || !focused.contains(openId ?? 0) {
                if let first = focused.first { open(first, animated: false) } else { closeNow() }
            }
            return
        }
        if openRequestedEffect() { return }
        if let current = openId ?? overlayId, !ids.contains(current) {
            closeNow()
        }
        openFirstMin()
    }

    /// Atualiza a pilha e mantém o controle fechado até o usuário abrir a linha.
    private func revealAdded(_ ids: [UInt32], proxy: ScrollViewProxy) {
        guard tabbed, let layer = model.primarySelection else { return }
        let seen: Set<UInt32>? = model.seenEffectIds[layer]
        model.seenEffectIds[layer] = Set(ids)
        guard let seen else { return }
        let added = ids.filter { !seen.contains($0) }
        guard let last = added.last else { return }
        pendingPick = nil
        // UI v2 (teste, E2 do AM): o efeito recém-adicionado já abre nos parâmetros.
        if UiV2.shared.ligada && added.count == 1 && openId == nil {
            DispatchQueue.main.async { open(last, animated: true) }
            return
        }
        if openId == nil {
            DispatchQueue.main.async {
                withAnimation(.easeOut(duration: 0.25)) { proxy.scrollTo(last, anchor: .bottom) }
            }
        }
    }

    /// ABRE os controles de um efeito: com `animated`, o cabeçalho nasce sobre a
    /// linha tocada e o corpo desdobra para baixo (recorte + deslocamento, 200 ms);
    /// a lista some no início (referência: invisível antes da animação).
    private func open(_ id: UInt32, animated: Bool) {
        guard let layer = model.primarySelection else { return }
        if openId != id { closePuppetCard() }
        if pointStage.active && pointStage.effect != id { pointStage.deactivate() }
        effectMenuOpen = false
        overlayToken += 1
        openId = id
        overlayId = id
        openPuppetCard()
        model.loadParams(layerId: layer, effectId: id)
        chooseFirstParam(id)
        refreshExpressions()
        updateTimelineFocus()
        if animated && tabbed {
            overlayFrom = (rowFrames[id]?.minY ?? gap) - gap
            overlayProgress = 0
            DispatchQueue.main.async { withAnimation(Self.openAnimation) { overlayProgress = 1 } }
        } else {
            overlayProgress = 1
        }
    }

    /// FECHA (tocar no cabeçalho): o inverso da abertura; no fim, a lista volta.
    private func close(animated: Bool) {
        guard tabbed, let id = openId ?? overlayId else { return }
        guard animated else { closeNow(); return }
        pointStage.deactivate()
        closePuppetCard()
        effectMenuOpen = false
        if let layer = loadedLayer { model.hideTimelineEffectEditor(layer, effect: id, owner: timelineEditorOwner) }
        openId = nil
        selected = nil
        overlayToken += 1
        let token = overlayToken
        overlayFrom = (rowFrames[id]?.minY ?? (overlayFrom + gap)) - gap
        withAnimation(Self.openAnimation) { overlayProgress = 0 }
        DispatchQueue.main.asyncAfter(deadline: .now() + Double(FxParamMath.OPEN_MS) / 1000) {
            guard overlayToken == token else { return }
            overlayId = nil
            if openId == nil { model.clearEffectParameterFocus(owner: timelineEditorOwner) }
        }
    }

    /// Fecha na hora, sem animar (🗑 do cabeçalho, efeito que sumiu, outra camada).
    private func closeNow() {
        pointStage.deactivate()
        closePuppetCard()
        effectMenuOpen = false
        if let layer = loadedLayer, let id = openId ?? overlayId {
            model.hideTimelineEffectEditor(layer, effect: id, owner: timelineEditorOwner)
        }
        openId = nil
        selected = nil
        overlayToken += 1
        overlayId = nil
        overlayProgress = 0
        model.clearEffectParameterFocus(owner: timelineEditorOwner)
    }

    private func openPuppetCard() {
        guard let layer = model.primarySelection, let id = openId,
              model.effects.contains(where: { $0.effectId == id && $0.typeId == PuppetStageState.type }) else { return }
        puppet.open(layer, Int32(truncatingIfNeeded: id))
    }

    private func closePuppetCard() {
        guard let id = openId, loadedLayer == puppet.layer,
              puppet.effect == Int32(truncatingIfNeeded: id) else { return }
        puppet.close(puppet.effect)
    }

    /// Os controles abertos escolhem a primeira linha principal animável (◆± e
    /// Curva miram nela). 1º efeito da camada aberto sozinho: um ponto já entra
    /// ATIVO no preview com o guia longo.
    private func chooseFirstParam(_ id: UInt32) {
        if model.effects.contains(where: { $0.effectId == id && $0.typeId == fxEffectTypeId("aurea.distort.mesh_warp") }) {
            selected = nil
            return
        }
        guard selected?.effect != id else { return }
        let all = layout(id).all
        let first = all.first(where: { $0.flags & 1 != 0 && fxComponentCount(Int($0.type)) > 0 && $0.enabled })
            ?? all.first(where: { fxComponentCount(Int($0.type)) > 0 })
        selected = first.map { EffectParamSelection(effect: id, param: $0.index, component: 0) }
        // O Liquid Glass abre sempre com a peça na tela: arrastar e esticar pela prévia.
        if let first, !locked, let layer = model.primarySelection,
           model.effects.contains(where: { $0.effectId == id && $0.typeId == fxLiquidGlassType }),
           fxEffectParamDraggable(type: Int(first.type), flags: first.flags) {
            pointStage.activate(layer, effect: id, param: first.index, control: FxParamMath.controlFor(first.control, Int(first.type)),
                                label: display(first, effectId: id).label, guide: nil)
        }
    }

    /// O parâmetro ativo no preview some quando o efeito fecha ou troca.
    private func syncStage() {
        guard pointStage.active else { return }
        if openId == nil || pointStage.effect != openId || pointStage.layer != model.primarySelection { pointStage.deactivate() }
    }

    /// Escolhe a linha (◆± e Curva miram nela). `explicit` = toque no rótulo ou num
    /// eixo: um ponto/XYZ/orientação fica ATIVO no preview e o guia aparece.
    private func choose(_ param: EffectParamItem, effect: UInt32, component: Int, explicit: Bool) {
        selected = EffectParamSelection(effect: effect, param: param.index, component: component)
        guard explicit, let layer = model.primarySelection else { return }
        if fxEffectParamDraggable(type: Int(param.type), flags: param.flags) && param.enabled && !locked {
            pointStage.activate(layer, effect: effect, param: param.index, control: FxParamMath.controlFor(param.control, Int(param.type)),
                                label: display(param, effectId: effect).label, guide: .short)
        } else {
            pointStage.deactivate()
        }
    }

    private func tapRow(_ effect: EffectItem) {
        guard overlayId == nil, dragId == nil, liftedTap != effect.effectId else { return }
        if !effect.known { confirmUnknown(effect); return }
        if let tool = fxEffectToolOf(effect.typeId), tool == .cameraTrack || tool == .tracking {
            fxOpenEffectTool(tool, in: model)
            return
        }
        open(effect.effectId, animated: true)
    }

    /// Efeito AUSENTE (A.01; 1.2.2): "Plugin/Efeito ausente: <id>". Remover sempre;
    /// Instalar só quando o motor diz que é plugin (leva à aba Plugins). O que fica
    /// guardado (tipo, valores, keyframes) volta sozinho quando o plugin é instalado.
    private func confirmUnknown(_ effect: EffectItem) {
        let plugin = missingSource(effect) == Self.missingPlugin
        var actions: [SheetAction] = []
        if plugin {
            actions.append(SheetAction(AureaText.t("fx_missing_install"), enabled: !locked) { showPluginInstall() })
        }
        actions.append(SheetAction(AureaText.t("panel_remover"), destructive: true, enabled: !locked) {
            model.removeEffectWithUndo(effect.effectId)
        })
        model.actionSheet = ActionSheetRequest(title: displayName(effect),
                                               message: AureaText.t(plugin ? "fx_missing_plugin_message" : "fx_missing_effect_message"),
                                               actions: actions)
    }
    /// Engine::kMissingEffectPlugin (o mesmo número do Android).
    private static let missingPlugin: UInt32 = 2
    private func missingSource(_ effect: EffectItem) -> UInt32 {
        guard !effect.known, let layer = model.primarySelection else { return 0 }
        return model.engine.missingEffectSource(layer, effectId: effect.effectId)
    }
    /// O navegador de efeitos aberto na aba Plugins: lá se instala o .aureaplugin;
    /// instalado, o efeito ausente volta na pilha com os valores guardados.
    private func showPluginInstall() {
        guard model.primarySelection != nil, model.effectSearch == nil else { return }
        model.effectSearch = EffectSearchRequest(
            prefs: prefs, sorted: fxPickerEntries(model, layerHasAudio: hasAudio), onPick: pick,
            onFavorite: { entry in _ = prefs.toggleFavorite(entry.typeId) }, browse: true,
            onTool: { tool in fxOpenEffectTool(tool, in: model) }, plugins: true, tries: bare)
    }

    private func currentParam(_ index: UInt32) -> EffectParamItem? { model.effectParams.first { $0.index == index } }
    private func typeOf(_ effectId: UInt32) -> UInt32 { model.effects.first { $0.effectId == effectId }?.typeId ?? 0 }
    private func slot(_ param: EffectParamItem) -> FxParamSlot {
        FxParamSlot(index: Int(param.index), type: Int(param.type), min: param.minValue, max: param.maxValue, label: param.label, unit: param.unit, enumLabels: param.enumLabels)
    }
    /// O corpo dos controles (soltas, "Avançado" e seções) — regra de `fxEffectLayout`.
    private func layout(_ id: UInt32) -> FxLayout {
        let typeId = typeOf(id)
        let visible = model.effectParams.filter { $0.flags & 16 == 0 }
        if typeId == fxEffectTypeId("aurea.color.area_deep_light"), let mode = visible.first(where: { $0.index == 12 }) {
            let output = mode.value.first?.rounded() ?? 0
            let point = visible.first(where: { $0.index == 16 })?.value.first == 1
            func hasMap(_ index: UInt32) -> Bool { (visible.first(where: { $0.index == index })?.scalar ?? -1) >= 0 }
            let relevant = visible.filter { param in
                // O seletor de saída fica separado, sempre acima do restante.
                param.index != mode.index && AreaDeepLightControls.shows(param.index, output: output, point: point, hasMap: hasMap)
            }
            var result = fxEffectLayout(typeId, relevant)
            result.main.insert(mode, at: 0)
            if let maps = result.sections.firstIndex(where: { $0.key == "vfx_maps" }), maps > 0 {
                let section = result.sections.remove(at: maps)
                result.sections.insert(section, at: 0)
            }
            return result
        }
        return fxEffectLayout(typeId, visible, quickControls: fxColorStudioPrincipal(typeId))
    }
    /// Abre/recolhe uma seção (apresentação: sem desfazer) e relê o efeito.
    private func setSectionOpen(_ effect: UInt32, ordinal: Int, open: Bool) {
        guard let layer = model.primarySelection, ordinal > 0 else { return }
        if model.engine.setEffectSection(layer, effect: effect, section: UInt32(ordinal), open: open) {
            model.loadParams(layerId: layer, effectId: effect)
        }
    }
    /// A exibição da linha; casas pelo passo quando o efeito o declarou (P2-3).
    private func display(_ param: EffectParamItem, effectId: UInt32) -> FxParamDisplay {
        fxParamDisplay(typeOf(effectId), slot(param), step: param.step, rowFlags: param.rowFlags)
    }
    /// O passo por risco na unidade MOSTRADA (nunca 0).
    private func displayStep(_ param: EffectParamItem, _ d: FxParamDisplay) -> Float {
        let s = abs(fxParamStep(param) * d.scale)
        return s > 0 && s.isFinite ? s : 1
    }
    private func displayName(_ effect: EffectItem) -> String {
        // 1.2.2: ausente = "Plugin/Efeito ausente: <id>" (o nome do motor é o id).
        guard effect.known else {
            return AureaText.t(missingSource(effect) == Self.missingPlugin ? "fx_missing_plugin_name" : "fx_missing_effect_name",
                               effect.name)
        }
        return fxEffectDisplayName(effect.typeId, effect.name)
    }
    /// A linha responde agora? (motor: habilitação cruzada e interruptor da seção).
    private func rowEnabled(_ param: EffectParamItem) -> Bool { param.enabled && param.flags & 16 == 0 && !locked }
    /// "Desligado por …" quando se sabe quem desliga (o interruptor da seção).
    private func disabledText(_ by: String?) -> String {
        guard let by, !by.isEmpty else { return AureaText.t("om_fx_disabled") }
        return AureaText.t("om_fx_disabled_by", by)
    }
    /// Escrita guardada: só na mesma camada/projeto/composição, destravada e com o efeito aberto.
    private func writeGuard(_ effect: UInt32) -> () -> Bool {
        let project = model.projectGeneration
        let composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        let layer = model.primarySelection
        return {
            layer != nil && model.projectGeneration == project && model.primarySelection == layer &&
                (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition &&
                model.selectedLayer?.locked != true && openId == effect
        }
    }
    private func rowIdentity(_ effect: UInt32, _ index: UInt32) -> String {
        "effect.row:\(model.projectGeneration):\(model.composition[AureaCompositionId] ?? ""):\(model.primarySelection ?? 0):\(effect):\(index)"
    }

    // =========================================================================
    // P0-2 · A LISTA
    // =========================================================================

    private var list: some View {
        ScrollViewReader { proxy in
            ScrollView(.vertical) {
                VStack(spacing: 0) {
                    if tabbed { addRow }
                    if tabbed && model.selectedLayer?.adjustment == true { adjustmentIntensity.padding(.top, gap) }
                    if tabbed && model.selectedLayer?.kind == 4 {
                        PanelItemRow(glyph: CupertinoGlyph.Textformat, title: AureaText.t("la_animators"), tag: "effects.text.animators") {
                            AnimationPanelRequest.tab = .text
                            model.openPanel(.animation)
                        }.padding(.top, gap)
                    }
                    ForEach(tools, id: \.key) { tool in toolRow(tool).padding(.top, gap) }
                    ForEach(ordered) { effect in
                        swipeable(effect) { listRow(effect) }
                            .background(GeometryReader { geometry in
                                Color.clear
                                    .preference(key: EffectCardFrames.self, value: [effect.effectId: geometry.frame(in: .named("effect-list"))])
                                    .preference(key: EffectRowSlots.self, value: [effect.effectId: geometry.frame(in: .named(Self.listContentSpace))])
                            })
                            .offset(y: dragId == effect.effectId ? dragOffset : 0)
                            .zIndex(dragId == effect.effectId ? 1 : 0)
                            .padding(.top, gap)
                            .id(effect.effectId)
                    }

                    if !tabbed, ordered.isEmpty, let type = focusedType {
                        // Relatório #25: os controles por letra aparecem direto — o efeito entra
                        // sozinho ao abrir a face (par do Android); o botão fica de reserva.
                        Color.clear.frame(height: 0).task(id: model.primarySelection) {
                            guard let layer = model.primarySelection, !(model.selectedLayer?.locked ?? false) else { return }
                            model.mutate { $0.addEffect(type, toLayer: layer, at: UInt32.max) }
                        }
                        Button {
                            guard let layer = model.primarySelection else { return }
                            model.mutate { $0.addEffect(type, toLayer: layer, at: UInt32.max) }
                        } label: {
                            Text(AureaText.t("t3d_enable_letters")).font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                                .frame(maxWidth: .infinity).frame(height: FxParamMath.ROW_LIST)
                                .background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AureaSkin.radius(5)))
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(AureaPressStyle(shrink: 1))
                        .padding(.vertical, gap)
                    }
                }
                .padding(.horizontal, gap)
                .padding(.bottom, gap)
                .coordinateSpace(name: Self.listContentSpace)
                // 0.4.4 (bug #4): a sonda que prende os gestos da lista ao UIScrollView
                // dela (mesmo quadro do espaço `listContentSpace`).
                .background(FxListTouchBridge(enabled: { tabbed && overlayId == nil && !locked },
                                              rtl: layoutDirection == .rightToLeft,
                                              hit: { point in
                                                  rowSlots.first(where: { $0.value.contains(point) }).map { (id: $0.key, frame: $0.value) }
                                              },
                                              onSwipe: { id, dx, ended in listSwipe(id, dx: dx, ended: ended) },
                                              onReorder: { id, dy, ended in listReorder(id, dy: dy, ended: ended) })
                    .accessibilityHidden(true))
            }
            .coordinateSpace(name: "effect-list")
            .scrollDisabled(dragId != nil)
            .accessibilityIdentifier("aurea.effects.stack")
            .onPreferenceChange(EffectCardFrames.self) { rowFrames = $0 }
            .onPreferenceChange(EffectRowSlots.self) { rowSlots = $0 }
            // Depois do enterLayer (onAppear do painel): o onAppear da lista pode vir ANTES.
            .onAppear { DispatchQueue.main.async { revealAdded(ordered.map(\.effectId), proxy: proxy) } }
            .onChange(of: ordered.map(\.effectId)) { ids in revealAdded(ids, proxy: proxy) }
        }
    }

    /// A LINHA DE UM EFEITO (`effect_list_item`): 37, raio 5, `fxListSurface` sem
    /// realce de toque; `▸` 18 a 30 % · nome 14 · selo 35 (cadeado Hyper, "!" de
    /// pesado, plugin) · 👁 (alvo 44×37) · ≡ a 15 % (alvo 32×37). Desligado: nome a
    /// 45 %. Toque = abrir os controles; TOQUE LONGO = erguer e arrastar.
    /// Ids `effects.expand|eye|grip.<id>` (iguais no Android).
    private func listRow(_ effect: EffectItem) -> some View {
        let id = fxEffectCardId(effect.typeId)
        let name = fxEffectDisplayName(effect.typeId, effect.name)
        let lifted = dragId == effect.effectId
        let index = shown.firstIndex(where: { $0.effectId == effect.effectId }) ?? 0
        let badge = badgeLabel(effect)
        return HStack(spacing: 0) {
            HStack(spacing: 0) {
                CupertinoGlyph.text(CupertinoGlyph.Sparkles, size: 14, color: effect.enabled ? AureaColors.accent : AureaColors.muted)
                    .frame(width: 18, height: 18)
                Text(displayName(effect))
                    .font(.aurea(size: 14))
                    .foregroundStyle(AureaColors.text)
                    .lineLimit(1)
                    .truncationMode(.tail)
                    .opacity(effect.enabled ? 1 : 0.45)
                    .padding(.leading, 6)
                    .frame(maxWidth: .infinity, alignment: .leading)
                badgeView(effect).frame(width: 35, height: FxParamMath.ROW_LIST)
            }
            .padding(.leading, 6)
            .frame(maxWidth: .infinity)
            .frame(height: FxParamMath.ROW_LIST)
            .contentShape(Rectangle())
            .onTapGesture { tapRow(effect) }
            // 0.4.4 (bug #4): o TOQUE LONGO para erguer não é mais gesto do SwiftUI na
            // linha (a 0.3.6 o fez simultâneo e a lista seguia sem rolar com 6–7
            // efeitos): mora em `FxListGestures`, no próprio UIScrollView da lista.
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t("fxui_a11y_expand", name))
            .accessibilityValue([effect.enabled ? "" : AureaText.t("fxui_effect_off"), badge].filter { !$0.isEmpty }.joined(separator: ", "))
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { tapRow(effect) }
            .accessibilityAction(named: AureaText.t("panel_mover_cima")) { if index > 0 { move(effect, toListIndex: index - 1) } }
            .accessibilityAction(named: AureaText.t("panel_mover_baixo")) { if index < shown.count - 1 { move(effect, toListIndex: index + 1) } }
            .accessibilityAction(named: AureaText.t("fxui_a11y_remove", name)) { model.removeEffectWithUndo(effect.effectId) }
            .accessibilityIdentifier("effects.expand." + id)
            Button { enable(effect, !effect.enabled) } label: {
                CupertinoGlyph.text(effect.enabled ? CupertinoGlyph.Eye : CupertinoGlyph.EyeSlash, size: 18,
                                    color: effect.enabled ? AureaColors.text : AureaColors.fxDisabledText)
                    .frame(width: 44, height: FxParamMath.ROW_LIST)
                    .contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .disabled(locked)
            .accessibilityLabel(AureaText.t(effect.enabled ? "fxui_a11y_disable" : "fxui_a11y_enable", name))
            .accessibilityIdentifier("effects.eye." + id)
            // ≡: o arrasto VERTICAL que começa aqui reordena na hora; o horizontal é o
            // deslizar (0.3.6). Os dois são de `FxListGestures` (0.4.4, bug #4): o
            // `highPriorityGesture` daqui tomava a rolagem que começava no canto direito.
            CupertinoGlyph.text(CupertinoGlyph.LineHorizontal3, size: 16, color: AureaColors.text.opacity(lifted ? 0.6 : 0.15))
                .frame(width: FxListGestures.gripWidth, height: FxParamMath.ROW_LIST)
                .contentShape(Rectangle())
                .accessibilityLabel(AureaText.t("fxui_a11y_drag", name))
                .accessibilityIdentifier("effects.grip." + id)
        }
        .frame(height: FxParamMath.ROW_LIST)
        .background(lifted ? AureaColors.fxSegmentOn : AureaColors.surface, in: RoundedRectangle(cornerRadius: 10))
    }

    /// O selo (35): cadeado do Hyper sem o acesso, "!" do efeito pesado ou a peça do plugin.
    @ViewBuilder private func badgeView(_ effect: EffectItem) -> some View {
        if HyperEffectGate.locked(typeId: effect.typeId) {
            CupertinoGlyph.text(CupertinoGlyph.LockFill, size: 14, color: AureaColors.fxDisabledText)
        } else if let entry = model.effectCatalog.first(where: { $0.typeId == effect.typeId }), fxEffectCost(entry.effectClass) >= 3 {
            Text("!").font(.aurea(size: 13, weight: .black)).foregroundStyle(AureaColors.fxDisabledText)
        } else if fxIsPluginEffect(effect.typeId) {
            CupertinoGlyph.text(CupertinoGlyph.SquareStack3dUp, size: 14, color: AureaColors.fxDisabledText)
        } else {
            Color.clear
        }
    }
    private func badgeLabel(_ effect: EffectItem) -> String {
        if HyperEffectGate.locked(typeId: effect.typeId) { return AureaText.t("hyper_effect_locked") }
        if let entry = model.effectCatalog.first(where: { $0.typeId == effect.typeId }), fxEffectCost(entry.effectClass) >= 3 {
            return AureaText.t("fx_browser_heavy")
        }
        return fxIsPluginEffect(effect.typeId) ? AureaText.t("fxui_group_plugins") : ""
    }

    /// TOQUE LONGO (0,4 s) em qualquer ponto da linha (menos o 👁) ergue e arrasta
    /// para reordenar (`ItemTouchHelper` da referência); o arrasto vertical no ≡
    /// reordena na hora. Andar 4 pt antes do toque longo (o slop das réguas) solta
    /// o dedo para a rolagem ou para o deslizar. Quem reconhece é `FxListGestures`
    /// (UIKit, no UIScrollView da lista); aqui chega o deslocamento vertical desde o
    /// início e, no fim (soltar ou cancelar, sempre entregue), `ended`.
    private func listReorder(_ id: UInt32, dy: CGFloat, ended: Bool) {
        if ended { finishReorder(); return }
        guard let effect = shown.first(where: { $0.effectId == id }) else { return }
        reorder(effect, translation: dy)
    }

    /// Arrasto vertical: só a ordem local muda; a pilha recebe UM comando ao soltar.
    private func reorder(_ effect: EffectItem, translation: CGFloat, step: CGFloat? = nil) {
        guard !locked, bare || overlayId == nil else { return }
        if dragId == nil {
            dragId = effect.effectId
            dragOrder = shown.map(\.effectId)
            dragStart = dragOrder?.firstIndex(of: effect.effectId) ?? 0
            dragOffset = 0
            dragLift = 0
            rowBox.from = rowBox.live[effect.effectId]?.minY
            swipeId = nil; swipeOffset = 0; swipeAxis = 0
            liftedTap = effect.effectId
            UIImpactFeedbackGenerator(style: .light).impactOccurred()
        }
        guard dragId == effect.effectId, var order = dragOrder, let current = order.firstIndex(of: effect.effectId) else { return }
        let pitch = step ?? (FxParamMath.ROW_LIST + gap)
        let target = Swift.min(Swift.max(dragStart + Int((translation / pitch).rounded()), 0), order.count - 1)
        if target != current {
            order.remove(at: current)
            order.insert(effect.effectId, at: target)
            dragOrder = order
        }
        dragOffset = translation - CGFloat(target - dragStart) * pitch
    }

    private func finishReorder() {
        // O toque simples do mesmo dedo chega junto do soltar (antes ou depois daqui).
        if let lifted = liftedTap {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) { if liftedTap == lifted && dragId == nil { liftedTap = nil } }
        }
        guard let id = dragId else { return }
        let order = dragOrder
        dragId = nil; dragOrder = nil; dragOffset = 0; dragLift = 0; rowBox.from = nil
        guard let order, let destination = order.firstIndex(of: id),
              let current = shown.firstIndex(where: { $0.effectId == id }), current != destination,
              let effect = shown.first(where: { $0.effectId == id }) else { return }
        move(effect, toListIndex: destination)
    }

    /// DESLIZAR PARA A ESQUERDA (em toda linha da lista): passou de 35 % da largura
    /// (`fxSwipeCommits`), apaga com "Desfazer" no aviso; antes, volta. Atrás
    /// aparece a faixa vermelha com 🗑, na forma da linha.
    private func swipeable<Content: View>(_ effect: EffectItem, @ViewBuilder content: () -> Content) -> some View {
        let active = swipeId == effect.effectId
        let enabled = overlayId == nil && dragId == nil && !locked
        return ZStack(alignment: .trailing) {
            if active && swipeOffset < 0 {
                RoundedRectangle(cornerRadius: AureaSkin.radius(5)).fill(AureaColors.danger)
                    .overlay(alignment: .trailing) {
                        CupertinoGlyph.text(CupertinoGlyph.Trash, size: 18, color: AureaColors.text).padding(.trailing, 14)
                    }
                    .accessibilityHidden(true)
            }
            content().offset(x: active ? swipeOffset : 0)
        }
        // 0.4.4 (bug #4): o arrasto horizontal vem de `FxListGestures` (UIKit, no
        // UIScrollView da lista), não de um `DragGesture` simultâneo em cada linha.
        .accessibilityHint(enabled ? AureaText.t("fxui_a11y_swipe_delete") : "")
    }
    /// O deslizar em curso: `dx` é o deslocamento horizontal (da tela) desde o início.
    /// O eixo já foi travado por `FxListGestures` (`fxSwipeIsHorizontal`, a mesma
    /// regra do Android): vertical é a rolagem da lista e nem chega aqui.
    private func listSwipe(_ id: UInt32, dx: CGFloat, ended: Bool) {
        if ended { settleSwipe(id); return }
        guard overlayId == nil, dragId == nil, !locked else { return }
        if swipeId != id { swipeId = id; swipeOffset = 0 }
        swipeAxis = 1
        // Tela em árabe: o "para o início da linha" é para a direita.
        let logical = layoutDirection == .rightToLeft ? -dx : dx
        let width = rowFrames[id]?.width ?? 0
        swipeOffset = Swift.min(0, Swift.max(-width, logical))
    }
    /// Soltar ou gesto cancelado (o UIKit sempre entrega um dos dois): passou do
    /// limite, apaga com "Desfazer"; senão volta. Só uma vez por deslizar.
    private func settleSwipe(_ effectId: UInt32) {
        guard swipeId == effectId else { return }
        let width = rowFrames[effectId]?.width ?? 0
        if swipeAxis == 1 && dragId == nil && fxSwipeCommits(dx: swipeOffset, width: width, minimum: 96) {
            withAnimation(.easeOut(duration: 0.16)) { swipeOffset = -width }
            model.removeEffectWithUndo(effectId)
            swipeId = nil; swipeOffset = 0; swipeAxis = 0
        } else {
            withAnimation(.easeOut(duration: 0.2)) { swipeOffset = 0 }
            swipeAxis = 0
        }
    }

    /// "+ ADICIONAR EFEITO" (`effect_list_add`): 37, raio 5, `fxLowSurface`
    /// (pressionado `fxListSurface`), "+" 12 e o texto 14 centralizados.
    /// Contêiner `effects.add.row`, tocável `aurea.effects.add` (mantido).
    private var addRow: some View {
        let ink: Color = AureaSkin.on ? .white : AureaColors.accent
        return Button { showAdd() } label: {
            HStack(spacing: 8) {
                CupertinoGlyph.text(CupertinoGlyph.Plus, size: 16, color: ink)
                    .accessibilityHidden(true)
                Text(AureaText.t("panel_adicionar_efeito")).font(.aurea(size: 14, weight: .semibold))
                    .foregroundStyle(AureaSkin.on ? Color.white : AureaColors.text).frame(maxWidth: .infinity, alignment: .leading)
                CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 13, color: ink)
                    .mirrorsInRtl().accessibilityHidden(true)
            }
            .padding(.horizontal, 12)
            .frame(minHeight: 44)
            .contentShape(Rectangle())
        }
        .buttonStyle(FxAddRowStyle())
        .accessibilityLabel(AureaText.t("panel_adicionar_efeito"))
        .accessibilityIdentifier("aurea.effects.add")
        .padding(.top, gap)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("effects.add.row")
    }

    // --- Ferramentas-efeito na lista (máscaras, rastreio de câmera, legendas) ---
    /// As ferramentas que a camada usa, na ordem das linhas.
    /// Funções (F8, 13/11/2026): a lista de Efeitos mostra SÓ efeitos (par do EffectsPanel.kt).
    /// Máscara, legendas e rastreio de câmera têm porta própria (botão Máscara / Editar da
    /// grade, navegador de Efeitos, Funções do Aurea › Rastreio).
    private var tools: [FxEffectTool] { [] }
    /// A Máscara posta pelo catálogo fica na lista mesmo vazia (o painel fechou
    /// sem caminho): a linha é a volta para desenhar. Sai só pelo 🗑 dela.
    private var maskTool: Bool {
        maskCount > 0 || hasMatte || (model.primarySelection.map { model.maskToolLayers.contains($0) } ?? false)
    }
    /// Relê no motor o que a camada tem de cada ferramenta. O rastreio guardado
    /// é restaurado como o painel de rastreio faz ao aparecer.
    private func refreshTools() {
        guard tabbed, let id = model.primarySelection else { maskCount = 0; hasMatte = false; captionCount = 0; return }
        maskCount = fxMaskIds(model.engine.maskData(id)).count
        let matte = model.engine.trackMatte(id)
        hasMatte = matte.count > 1 && matte[0].int64Value != 0 && matte[1].intValue != 0
        captionCount = Int(model.engine.captionCount(id))
    }
    /// A LINHA DE UMA FERRAMENTA no formato da lista: glifo no lugar da seta,
    /// contagem no lugar do selo, 🗑 no lugar do olho, sem ≡. Tocar abre a
    /// ferramenta; a lixeira pede confirmação. Id `effects.tool.<chave>`.
    private func toolRow(_ tool: FxEffectTool) -> some View {
        let key = tool.key.split(separator: ".").last.map(String.init) ?? ""
        let count = tool == .mask ? maskCount : tool == .captions ? captionCount : 0
        let subtitle: String
        switch tool {
        case .mask:
            subtitle = maskCount > 0 ? AureaText.t("fxui_tool_masks_n", maskCount)
                : hasMatte ? AureaText.t("panel_recorte_outra_camada") : AureaText.t("fxui_tool_mask_empty")
        case .captions: subtitle = AureaText.t("fxui_tool_captions_n", captionCount)
        case .cameraTrack: subtitle = AureaText.t("fxui_tool_camera_ready")
        default: subtitle = ""   // funções do AUREA não ficam na lista de efeitos
        }
        return HStack(spacing: 0) {
            HStack(spacing: 0) {
                CupertinoGlyph.text(tool.glyph, size: 18, color: AureaColors.accent).frame(width: 18, height: 18)
                Text(tool.label).font(.aurea(size: 14)).foregroundStyle(AureaColors.text).lineLimit(1).truncationMode(.tail)
                    .padding(.leading, 6)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Text(count > 0 ? "\(count)" : "").font(.aurea(size: 12).monospacedDigit()).foregroundStyle(AureaColors.fxTipText)
                    .frame(width: 35)
            }
            .padding(.leading, 6)
            .frame(maxWidth: .infinity)
            .frame(height: FxParamMath.ROW_LIST)
            .contentShape(Rectangle())
            .onTapGesture { fxOpenEffectTool(tool, in: model) }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t("fxui_a11y_open", tool.label))
            .accessibilityValue(subtitle)
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { fxOpenEffectTool(tool, in: model) }
            .accessibilityIdentifier("effects.tool." + key)
            if tool != .cameraTrack {
                Button { confirmRemoveTool(tool) } label: {
                    CupertinoGlyph.text(CupertinoGlyph.Trash, size: 18, color: AureaColors.fxListIcon)
                        .frame(width: 44, height: FxParamMath.ROW_LIST)
                        .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .disabled(locked)
                .accessibilityLabel(AureaText.t("fxui_a11y_remove", tool.label))
                .accessibilityIdentifier("effects.tool.remove." + key)
            } else {
                Color.clear.frame(width: 44, height: FxParamMath.ROW_LIST)
            }
            Color.clear.frame(width: 32, height: FxParamMath.ROW_LIST)
        }
        .frame(height: FxParamMath.ROW_LIST)
        .background(AureaColors.fxListSurface, in: RoundedRectangle(cornerRadius: AureaSkin.radius(5)))
    }
    private func confirmRemoveTool(_ tool: FxEffectTool) {
        let question = AureaText.t(tool == .mask ? "fxui_tool_remove_masks_q" : "fxui_tool_remove_captions_q")
        model.actionSheet = ActionSheetRequest(title: tool.label, message: question,
                                               actions: [SheetAction(AureaText.t("panel_remover"), destructive: true) { removeTool(tool) }])
    }
    /// TIRA a ferramenta da camada: todas as máscaras (um passo de desfazer) ou as
    /// legendas geradas. O rastreio de câmera não tem "tirar" (paridade Android).
    private func removeTool(_ tool: FxEffectTool) {
        guard let id = model.primarySelection, model.selectedLayer?.locked != true else { return }
        switch tool {
        case .mask:
            // Tirar a linha tira tudo o que ela mostra: as máscaras e o recorte por outra camada.
            model.dropMaskTool(id)
            let ids = fxMaskIds(model.engine.maskData(id))
            let matte = (model.engine.trackMatte(id).first?.int64Value ?? 0) != 0
            guard !ids.isEmpty || matte else { refreshTools(); return }
            model.beginGesture("remover máscaras")
            for mask in ids { _ = model.engine.removeMask(id, mask: mask) }
            if matte { _ = model.engine.setTrackMatteForLayer(id, matte: 0, mode: 0) }
            model.endGesture()
            model.selectedMask = nil; model.selectedMaskPoint = nil; model.maskDrawing = false
        case .captions:
            model.engine.removeCaptions(id)
        default:
            // Rastreio de câmera e as funções do AUREA não entram na pilha: nada a tirar.
            return
        }
        model.refreshModel(force: true); refreshTools()
    }

    /// "Intensidade da camada de ajuste": a opacidade da camada, 0–100 %, como linha de slider.
    private var adjustmentIntensity: some View {
        let value = ((model.detail["opacity"] as? NSNumber)?.floatValue ?? 1) * 100
        let label = AureaText.t("panel_opacidade")
        let text = comUnidade(numeroPtBr(value, casas: 0), "%")
        let boxH = FxParamMath.ROW_SLIDER - 2 * FxParamMath.LABEL_MARGIN
        if bare {
            let title = AureaText.t("panel_intensidade_camada_ajuste")
            return AnyView(MinParam(label: title, value: text, tag: "effects.intensity", enabled: !locked, look: opacityLook, onValue: {
                model.numericKeypad = KeypadRequest(title: title, value: value, unit: "%", min: 0, max: 100, decimals: 0, onValue: { setOpacity($0) })
            }) {
                AureaSlider(value: value, min: 0, max: 100, origin: 0, step: 1, snaps: [100], enabled: !locked,
                            identifier: "effects.intensity.slider",
                            accessibilityLabel: AureaText.t("om_fx_slider", title), accessibilityValue: text,
                            onBegin: { model.beginGesture("opacidade") }, onValue: { setOpacity($0) }, onEnd: { model.endGesture() })
            })
        }
        return AnyView(VStack(alignment: .leading, spacing: 0) {
            Text(AureaText.t("panel_intensidade_camada_ajuste"))
                .font(.aurea(size: 12)).foregroundStyle(AureaColors.fxTipText)
                .padding(.leading, 8).padding(.top, 6)
            HStack(spacing: 0) {
                FxParamLabel(label: label, height: boxH, active: true, keyframe: opacityLook)
                    .padding(FxParamMath.LABEL_MARGIN)
                AureaSlider(value: value, min: 0, max: 100, origin: 0, step: 1, snaps: [100], enabled: !locked,
                            identifier: "effects.intensity.slider",
                            accessibilityLabel: AureaText.t("om_fx_slider", AureaText.t("panel_intensidade_camada_ajuste")),
                            accessibilityValue: text,
                            onBegin: { model.beginGesture("opacidade") }, onValue: { setOpacity($0) }, onEnd: { model.endGesture() })
                    .frame(height: FxParamMath.ROW_RULER - 12)  // 1.0.8: o slider é régua
                FxValueBox(text: text, height: boxH, enabled: !locked) {
                    model.numericKeypad = KeypadRequest(title: label, value: value, unit: "%", min: 0, max: 100, decimals: 0, onValue: { setOpacity($0) })
                }
                .padding(FxParamMath.LABEL_MARGIN)
            }
            .frame(height: FxParamMath.ROW_SLIDER)
        }
        .background(AureaColors.fxListSurface, in: RoundedRectangle(cornerRadius: AureaSkin.radius(5)))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("effects.intensity"))
    }
    private var opacityLook: KeyframeLook {
        guard let layer = model.primarySelection else { return .none }
        let keys = (model.keysForLayer(layer) ?? []).filter { $0.property == 12 }
        return keys.contains(where: { $0.time == model.localPlayhead }) ? .keyHere : keys.isEmpty ? .none : .animated
    }
    private func setOpacity(_ value: Float) {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        model.setTransform(12, value: Swift.min(1, Swift.max(0, value / 100)), layer: layer)
    }

    // =========================================================================
    // O TRILHO (01/01/2027): os efeitos empilhados ao lado do trilho; o tocado abre no lugar,
    // com os grupos em palavras e os ajustes. Par do Android: EffectsPanel.kt (`FxMinBody`).
    // =========================================================================

    private static let trailRow: CGFloat = 46

    /// O efeito aberto.
    private var openEffect: EffectItem? { shown.first { $0.effectId == openId } }

    /// Efeitos com ferramenta própria no alto da primeira aba (`specialTools`).
    private static let toolTypes: Set<UInt32> = Set([
        bgRemoveEffectKey, "aurea.distort.headbop", "aurea.key.rotobrush", "aurea.ai.depth_map", "aurea.time.remap",
        "aurea.distort.mesh_warp", "aurea.move.autobeat", "aurea.distort.puppet", "aurea.rig.face", "aurea.rig.deformers",
        "aurea.light.saber", "aurea.layout.grid_builder",
    ].map { fxEffectTypeId($0) })

    /// Os grupos de ajustes do efeito, um por aba. Remapear tempo é uma tela só.
    private func minPages(_ effect: EffectItem) -> [FxMinPage] {
        let main = AureaText.t("studio_level_main")
        guard effect.known, effect.typeId != fxEffectTypeId("aurea.time.remap") else { return [FxMinPage(id: "main", title: main, rows: [])] }
        let body = layout(effect.effectId)
        var pages: [FxMinPage] = []
        if !body.main.isEmpty || body.isEmpty || Self.toolTypes.contains(effect.typeId) || !model.engine.effectPresets(effect.typeId).isEmpty {
            pages.append(FxMinPage(id: "main", title: main, rows: body.main))
        }
        for section in body.sections {
            let by: String = section.toggle.map { display($0, effectId: effect.effectId).label } ?? section.label
            pages.append(FxMinPage(id: "s\(section.ordinal)", title: sectionTitle(section, effect),
                                   rows: (section.toggle.map { [$0] } ?? []) + section.params, toggle: section.toggle?.index, disabledBy: by))
        }
        if !body.advanced.isEmpty { pages.append(FxMinPage(id: "advanced", title: AureaText.t("om_fx_advanced"), rows: body.advanced)) }
        return pages
    }

    /// Um ajuste escolhido de fora (curva, linha do tempo, prévia) leva ao grupo dele.
    private func followPage() {
        guard bare, let choice = selected, choice.effect == openId, let effect = openEffect else { return }
        let pages = minPages(effect)
        let now: String? = pages.first { $0.id == minPage }?.id ?? pages.first?.id
        guard let home = pages.first(where: { page in page.rows.contains { $0.index == choice.param } }), home.id != now else { return }
        minPage = home.id
    }

    private func pickPage(_ id: String, _ pages: [FxMinPage]) {
        minPage = id
        guard let effect = openId, let page = pages.first(where: { $0.id == id }),
              let first = page.rows.first(where: { $0.flags & 1 != 0 && fxComponentCount(Int($0.type)) > 0 && $0.enabled }) else { return }
        choose(first, effect: effect, component: 0, explicit: false)
    }

    private var minBody: some View {
        let effect: EffectItem? = openEffect
        let title: String? = stripAway ? effect.map { displayName($0) } : nil
        return ScrollViewReader { proxy in
            ScrollView(.vertical) {
                LazyVStack(spacing: 0) {
                    if tabbed {
                        AnyView(trailIntro)
                        ForEach(ordered) { item in AnyView(trailItem(item)).id(item.effectId).zIndex(dragId == item.effectId ? 1 : 0) }
                    } else if let effect {
                        AnyView(minSettings(effect))
                    } else if let type = focusedType {
                        // O editor embutido (letras do texto 3D, céu da nuvem) põe o efeito sozinho.
                        Color.clear.frame(height: 1).task(id: model.primarySelection) {
                            guard let layer = model.primarySelection, !locked else { return }
                            model.mutate { $0.addEffect(type, toLayer: layer, at: UInt32.max) }
                        }
                    }
                }
                .padding(.top, 4).padding(.bottom, 10)
                .coordinateSpace(name: Self.listContentSpace)
                .background(trailDrag)
            }
            .scrollDisabled(dragId != nil)
            .coordinateSpace(name: "fx.min")
            .onPreferenceChange(EffectRowSlots.self) { rowBox.slots = $0 }
            .onPreferenceChange(EffectCardFrames.self) { trailMoved($0) }
            .onAppear { if let openId { DispatchQueue.main.async { proxy.scrollTo(openId, anchor: .top) } } }
            .onChange(of: openId) { id in
                guard tabbed, let id else { return }
                // O que abriu sobe para o alto do painel.
                DispatchQueue.main.async { withAnimation(.easeOut(duration: 0.22)) { proxy.scrollTo(id, anchor: .top) } }
            }
            .onChange(of: minPage) { _ in if stripAway, let openId { proxy.scrollTo(openId, anchor: .top) } }
            .onChange(of: scrollToken) { _ in
                guard let index = scrollParam, let id = openId else { return }
                // No próximo giro: o ajuste pode estar numa aba que acabou de abrir (`followPage`).
                DispatchQueue.main.async { withAnimation(.easeOut(duration: 0.25)) { proxy.scrollTo("fx.param.\(id).\(index)", anchor: .center) } }
            }
        }
        .modifier(PanelTitleIfMin(on: tabbed, title: title))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(tabbed ? "aurea.effects.stack" : effect.map { "effects.settings." + fxEffectCardId($0.typeId) } ?? "effects.settings.empty")
    }

    private var trailDrag: some View {
        FxStripDragBridge(enabled: { tabbed && !locked },
                          hit: { point in rowBox.slots.first { $0.value.contains(point) }?.key },
                          onMove: { id, dy, ended in stripReorder(id, dy: dy, ended: ended) })
            .accessibilityHidden(true)
    }

    /// As linhas que aparecem andaram: o nome do aberto vai para a barra de cima quando a linha dele sai
    /// pelo alto e, ao erguer uma linha, ela continua embaixo do dedo enquanto os ajustes recolhem.
    private func trailMoved(_ frames: [UInt32: CGRect]) {
        rowBox.live = frames
        if let id = dragId {
            guard let from = rowBox.from, let now = frames[id]?.minY, let at = dragOrder?.firstIndex(of: id) else { return }
            let lift: CGFloat = from - (now - CGFloat(at - dragStart) * Self.trailRow)
            if abs(lift - dragLift) > 0.5 { dragLift = lift }
            return
        }
        let order = shown.map(\.effectId)
        var away = false
        if let openId, let at = order.firstIndex(of: openId) {
            if let frame = frames[openId] { away = frame.maxY <= 0 } else { away = !frames.keys.contains { (order.firstIndex(of: $0) ?? 0) < at } }
        }
        if stripAway != away { stripAway = away }
    }

    @ViewBuilder private var trailIntro: some View {
        if model.selectedLayer?.kind == 4 {
            HStack(spacing: 10) {
                CupertinoGlyph.text(CupertinoGlyph.Textformat, size: 21, color: AureaColors.text).frame(width: 34, height: 34)
                Text(AureaText.t("la_animators")).font(minFont(true, 14)).foregroundStyle(AureaColors.text).lineLimit(1)
                Spacer(minLength: 0)
                CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 13, color: AureaColors.muted).mirrorsInRtl().frame(width: 40, height: 40)
            }
            .padding(.leading, MinDims.trailGap)
            .frame(height: Self.trailRow)
            .contentShape(Rectangle())
            .onTapGesture { openAnimators() }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t("la_animators"))
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { openAnimators() }
            .accessibilityIdentifier("effects.text.animators")
        }
        if model.selectedLayer?.adjustment == true { adjustmentIntensity }
        if shown.isEmpty { FxBodyNotice(text: AureaText.t("amin_effects_empty")) }
    }

    private func openAnimators() {
        AnimationPanelRequest.tab = .text
        model.openPanel(.animation)
    }

    /// UM EFEITO da pilha e, quando é o aberto, os ajustes dele logo abaixo.
    private func trailItem(_ effect: EffectItem) -> some View {
        let dragged: Bool = dragId == effect.effectId
        return VStack(spacing: 0) {
            trailLine(effect)
                .background(dragged ? AureaSkin.panel : Color.clear)
                .offset(y: dragged ? dragOffset + dragLift : 0)
                .background(GeometryReader { geometry in
                    Color.clear
                        .preference(key: EffectRowSlots.self, value: [effect.effectId: geometry.frame(in: .named(Self.listContentSpace))])
                        .preference(key: EffectCardFrames.self, value: [effect.effectId: geometry.frame(in: .named("fx.min"))])
                })
            if openId == effect.effectId && dragId == nil { AnyView(minSettings(effect)) }
        }
    }

    /// Miniatura em folha, nome, olho e seta. Toque abre ou fecha; segurar e arrastar muda a ordem.
    private func trailLine(_ effect: EffectItem) -> some View {
        let name: String = displayName(effect)
        let card: String = fxEffectCardId(effect.typeId)
        let open: Bool = openId == effect.effectId && dragId == nil
        let eye: String = AureaText.t(effect.enabled ? "fxui_a11y_disable" : "fxui_a11y_enable", name)
        return HStack(spacing: 0) {
            HStack(spacing: 10) {
                trailThumb(effect).frame(width: 34, height: 34).clipShape(minLeafShape).opacity(effect.enabled ? 1 : 0.4)
                Text(name).font(minFont(true, 14)).foregroundStyle(AureaColors.text).lineLimit(1).truncationMode(.tail)
                    .opacity(effect.enabled ? 1 : 0.45)
                Spacer(minLength: 0)
                if HyperEffectGate.locked(typeId: effect.typeId) { HyperLockBadge().padding(.horizontal, 4) }
            }
            .frame(maxHeight: .infinity)
            .contentShape(Rectangle())
            .onTapGesture { tapMin(effect) }
            .modifier(FxTrailSpeech(name: name, open: open, state: trailState(effect), card: card, onTap: { tapMin(effect) }))
            .modifier(trailActions(effect, name: name))
            Button { enable(effect, !effect.enabled) } label: {
                CupertinoGlyph.text(effect.enabled ? CupertinoGlyph.Eye : CupertinoGlyph.EyeSlash, size: 21,
                                    color: effect.enabled ? AureaColors.text : AureaColors.muted)
                    .frame(width: 44, height: Self.trailRow).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .disabled(locked)
            .accessibilityLabel(eye)
            .accessibilityIdentifier("effects.eye." + card)
            CupertinoGlyph.text(CupertinoGlyph.ChevronDown, size: 14, color: AureaColors.muted)
                .rotationEffect(.degrees(open ? 180 : 0))
                .animation(.easeOut(duration: 0.18), value: open)
                .frame(width: 38, height: Self.trailRow)
                .contentShape(Rectangle())
                .onTapGesture { tapMin(effect) }
                .accessibilityHidden(true)
        }
        .padding(.leading, MinDims.trailGap)
        .frame(height: Self.trailRow)
    }

    @ViewBuilder private func trailThumb(_ effect: EffectItem) -> some View {
        if let entry = model.effectCatalog.first(where: { $0.typeId == effect.typeId }) {
            FxAfterThumb(entry: entry, store: model.effectPreviews)
        } else {
            CupertinoGlyph.text(effect.known ? CupertinoGlyph.Sparkles : CupertinoGlyph.ExclamationmarkTriangle, size: 20, color: AureaColors.muted)
        }
    }

    private func trailState(_ effect: EffectItem) -> String {
        [effect.enabled ? "" : AureaText.t("fxui_effect_off"), badgeLabel(effect)].filter { !$0.isEmpty }.joined(separator: ", ")
    }

    private func trailActions(_ effect: EffectItem, name: String) -> FxTrailActions {
        let order = shown.map(\.effectId)
        let at: Int = order.firstIndex(of: effect.effectId) ?? 0
        var actions = FxTrailActions(remove: AureaText.t("fxui_a11y_remove", name))
        guard !locked else { return actions }
        if at > 0 { actions.onBefore = { move(effect, toListIndex: at - 1) } }
        if at < order.count - 1 { actions.onAfter = { move(effect, toListIndex: at + 1) } }
        actions.onRemove = { model.removeEffectWithUndo(effect.effectId) }
        return actions
    }

    /// Os ajustes do efeito aberto: os grupos em palavras e as linhas do grupo escolhido.
    private func minSettings(_ effect: EffectItem) -> some View {
        let pages: [FxMinPage] = minPages(effect)
        let page: FxMinPage? = pages.first { $0.id == minPage } ?? pages.first
        return VStack(spacing: 0) {
            if pages.count > 1 {
                MinTabs(tabs: pages.map { MinTab(id: $0.id, label: $0.title, tag: "effects.page." + $0.id) },
                        selected: page?.id, size: 13.5, height: 38, edge: 0, onTab: { pickPage($0, pages) })
            }
            if let page {
                VStack(spacing: 0) {
                    if page.id == pages.first?.id { AnyView(minExtras(effect)) }
                    if page.id == "main" { AnyView(minHead(effect)) }
                    ForEach(page.rows) { param in
                        parameter(param, effect: effect.effectId, disabledBy: param.index == page.toggle ? nil : page.disabledBy)
                    }
                }
                .opacity(effect.enabled ? 1 : 0.45)
            }
        }
    }

    /// O que vale para o efeito inteiro, na primeira aba.
    @ViewBuilder private func minExtras(_ effect: EffectItem) -> some View {
        if effect.typeId == fxEffectTypeId("aurea.color.area_deep_light"), currentParam(12)?.scalar == areaDeepLightMapsOutput {
            FxBodyNotice(text: AureaText.t("deep_light_maps_hint"))
        }
        if effect.typeId == fxColorStudioLookType {
            AmNavRow(label: AureaText.t("fx_studio_look_import_ffx"), tag: "effects.looks.importFfx", enabled: !locked) {
                OmegaChromeRequests.shared.aeImport = .aeImport
            }
        }
    }

    /// O alto da aba principal: avisos, a ferramenta do efeito, as variações e o gráfico do EQ.
    @ViewBuilder private func minHead(_ effect: EffectItem) -> some View {
        if !effect.known {
            FxBodyNotice(text: AureaText.t("panel_este_efeito_saiu_catalogo_ele_nao"))
        } else {
            specialTools(effect)
            if effect.typeId != fxEffectTypeId("aurea.time.remap") {
                if layout(effect.effectId).isEmpty {
                    FxBodyNotice(text: AureaText.t("panel_este_efeito_nao_tem_ajustes"))
                } else {
                    variationRow(effect)
                    if effect.typeId == fxEffectTypeId("aurea.audio.parametric_eq") {
                        FxEqResponseGraph(values: (0..<12).map { i in model.effectParams.first { $0.index == UInt32(i) }?.scalar ?? 0 })
                    }
                }
            }
        }
    }

    private func toggleAllEffects() {
        let effects = shown
        let anyOn = effects.contains(where: \.enabled)
        model.beginGesture(anyOn ? "desligar efeitos" : "ligar efeitos")
        for effect in effects where effect.enabled == anyOn { enable(effect, !anyOn) }
        model.endGesture()
    }

    private func pasteEffects() {
        model.engine.pasteEffects(model.editingSelection.map { NSNumber(value: $0) }); model.refreshModel(force: true)
    }

    private func isStageTool(_ effect: EffectItem) -> Bool {
        guard let tool = fxEffectToolOf(effect.typeId) else { return false }
        return tool == .cameraTrack || tool == .tracking
    }

    private func tapMin(_ effect: EffectItem) {
        guard dragId == nil, liftedTap != effect.effectId else { return }
        if !effect.known { confirmUnknown(effect); return }
        if let tool = fxEffectToolOf(effect.typeId), tool == .cameraTrack || tool == .tracking {
            fxOpenEffectTool(tool, in: model)
            return
        }
        guard openId != effect.effectId else { closeNow(); return }
        pointStage.deactivate()
        open(effect.effectId, animated: false)
    }

    /// O arrasto da pilha: o passo é a altura da linha.
    private func stripReorder(_ id: UInt32, dy: CGFloat, ended: Bool) {
        if ended { finishReorder(); return }
        guard let effect = shown.first(where: { $0.effectId == id }) else { return }
        reorder(effect, translation: dy, step: Self.trailRow)
    }

    // =========================================================================
    // P0-3 · OS CONTROLES SOBREPOSTOS
    // =========================================================================

    /// Os controles de UM efeito sobre a lista: cabeçalho de 37 (`▾ · Nome · ⋮ ·
    /// 🗑`) e o corpo rolável, cantos de 5, `fxListSurface`. Abre a partir da
    /// linha: recorte vertical de [0, linha] até [0, H] e deslocamento da posição
    /// da linha até 0, juntos. Ids `effects.settings.<id>`, `effects.settings.header`,
    /// `effects.more.<id>`, `effects.remove.<id>`.
    private func settingsOverlay(_ effect: EffectItem, height: CGFloat) -> some View {
        let cardId = fxEffectCardId(effect.typeId)
        let collapsed = gap + FxParamMath.ROW_LIST
        let reveal = collapsed + Swift.max(0, height - collapsed) * overlayProgress
        return VStack(spacing: 0) {
            settingsHeader(effect, cardId: cardId)
            settingsBody(effect).frame(maxHeight: .infinity)
        }
        .background(AureaColors.fxListSurface, in: RoundedRectangle(cornerRadius: AureaSkin.radius(5)))
        .clipShape(RoundedRectangle(cornerRadius: AureaSkin.radius(5)))
        .padding(gap)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .mask(alignment: .top) { Rectangle().frame(height: reveal) }
        .offset(y: overlayFrom * (1 - overlayProgress))
        .accessibilityElement(children: .contain)
        .accessibilityLabel(AureaText.t("om_fx_effect_controls", fxEffectDisplayName(effect.typeId, effect.name)))
        .accessibilityIdentifier("effects.settings." + cardId)
    }

    private func settingsHeader(_ effect: EffectItem, cardId: String) -> some View {
        let name = fxEffectDisplayName(effect.typeId, effect.name)
        return HStack(spacing: 0) {
            HStack(spacing: 0) {
                CupertinoGlyph.text(CupertinoGlyph.ChevronDown, size: 18, color: AureaColors.text.opacity(0.9))
                    .frame(width: 18, height: 18)
                Text(displayName(effect))
                    .font(.aurea(size: 14))
                    .foregroundStyle(AureaColors.text)
                    .lineLimit(1)
                    .truncationMode(.tail)
                    .opacity(effect.enabled ? 1 : 0.45)
                    .padding(.leading, 6).padding(.trailing, 4)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(.leading, 8)
            .frame(maxWidth: .infinity)
            .frame(height: FxParamMath.ROW_LIST)
            .contentShape(Rectangle())
            .onTapGesture { close(animated: true) }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t("fxui_a11y_collapse", name))
            .accessibilityAddTraits(.isHeader)
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { close(animated: true) }
            .accessibilityIdentifier("effects.settings.header")
            Button { effectMenuOpen = true } label: {
                CupertinoGlyph.text(CupertinoGlyph.Ellipsis, size: 20, color: AureaColors.fxListIcon)
                    .rotationEffect(.degrees(90))
                    .frame(width: 44, height: FxParamMath.ROW_LIST)
                    .contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(AureaText.t("app_a11y_more_options", name))
            .accessibilityIdentifier("effects.more." + cardId)
            .aureaAnchoredMenu(isPresented: $effectMenuOpen, width: 315, alignEnd: true, tag: "effects.menu") {
                effectMenuEntries(effect)
            }
            Button {
                closeNow()
                model.removeEffectWithUndo(effect.effectId)
            } label: {
                CupertinoGlyph.text(CupertinoGlyph.Trash, size: 18, color: AureaColors.fxListIcon)
                    .frame(width: 44, height: FxParamMath.ROW_LIST)
                    .contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .disabled(locked)
            .accessibilityLabel(AureaText.t("fxui_a11y_remove", name))
            .accessibilityIdentifier("effects.remove." + cardId)
        }
        .frame(height: FxParamMath.ROW_LIST)
    }

    /// O CORPO, na ordem do P0-3: 1) ferramentas do efeito especial; 2) "Variação"
    /// (≥ 2 presets); 3) linhas soltas; 4) "Avançado" desenhado como seção
    /// (recolhida); 5) seções do motor. Seção recolhida não lista os membros.
    private func settingsBody(_ effect: EffectItem) -> some View {
        let id = effect.effectId
        let bodyLayout = layout(id)
        let advancedIsOpen = advancedOpen.contains(id)
        return ScrollViewReader { proxy in
            ScrollView(.vertical) {
                VStack(spacing: 0) {
                    // 1.0.8: no fim dos controles, sem quique (o toque seguinte vale).
                    ScrollBounceProbe(bounces: false).frame(width: 0, height: 0).accessibilityHidden(true)
                    if !effect.known {
                        FxBodyNotice(text: AureaText.t("panel_este_efeito_saiu_catalogo_ele_nao"))
                    } else {
                        if effect.typeId == fxEffectTypeId("aurea.color.area_deep_light"), currentParam(12)?.scalar == areaDeepLightMapsOutput {
                            FxBodyNotice(text: AureaText.t("deep_light_maps_hint"))
                        }
                        if effect.typeId == fxColorStudioLookType {
                            Button(AureaText.t("fx_studio_look_import_ffx")) {
                                OmegaChromeRequests.shared.aeImport = .aeImport
                            }
                            .frame(maxWidth: .infinity, minHeight: 44)
                            .disabled(locked)
                            .accessibilityIdentifier("effects.looks.importFfx")
                        }
                        specialTools(effect)
                        if effect.typeId != fxEffectTypeId("aurea.time.remap") {
                            if bodyLayout.isEmpty {
                                FxBodyNotice(text: AureaText.t("panel_este_efeito_nao_tem_ajustes"))
                            } else {
                                variationRow(effect)
                                // EQ paramétrico: o gráfico da resposta em cima das bandas.
                                if effect.typeId == fxEffectTypeId("aurea.audio.parametric_eq") {
                                    FxEqResponseGraph(values: (0..<12).map { i in model.effectParams.first { $0.index == UInt32(i) }?.scalar ?? 0 })
                                }
                                ForEach(bodyLayout.main) { param in parameter(param, effect: id, disabledBy: nil) }
                                ForEach(bodyLayout.sections) { section in sectionView(section, effect: effect) }
                                // Funções (F8): "Avançado" é a ÚLTIMA seção, no mesmo nível das outras.
                                if !bodyLayout.advanced.isEmpty {
                                    FxSectionHeader(title: AureaText.t("om_fx_advanced"), open: advancedIsOpen,
                                                    count: bodyLayout.advanced.count, identifier: "effects.section.\(id).advanced",
                                                    onOpen: { value in
                                                        if value { advancedOpen.insert(id) } else { advancedOpen.remove(id) }
                                                    })
                                    if advancedIsOpen {
                                        ForEach(bodyLayout.advanced) { param in parameter(param, effect: id, disabledBy: nil) }
                                    }
                                }
                            }
                        }
                    }
                }
                .padding(.bottom, 6)
            }
            .onChange(of: scrollToken) { _ in
                guard let index = scrollParam else { return }
                withAnimation(.easeOut(duration: 0.25)) { proxy.scrollTo("fx.param.\(id).\(index)", anchor: .center) }
            }
        }
        .opacity(effect.enabled ? 1 : 0.45)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("effects.settings.body")
    }

    /// As ferramentas dos efeitos especiais (como antes, agora no topo do corpo).
    @ViewBuilder private func specialTools(_ effect: EffectItem) -> some View {
        let type = effect.typeId
        let localAiBit: UInt32 = type == fxEffectTypeId("aurea.ai.depth_map") ? 1 : type == fxEffectTypeId("aurea.key.rotobrush") ? 2 : 0
        if type == fxEffectTypeId(bgRemoveEffectKey) {
            RotoPaintCardTools(effectId: effect.effectId, automatic: true)
                .padding(.horizontal, 6).padding(.vertical, 4)
        }
        if type == fxEffectTypeId("aurea.distort.headbop") {
            HeadbopCardTools(effectId: effect.effectId).padding(.horizontal, 6).padding(.vertical, 4)
        }
        if type == fxEffectTypeId("aurea.key.rotobrush") {
            RotoPaintCardTools(effectId: effect.effectId)
                .padding(.horizontal, 6).padding(.vertical, 4)
        }
        if effect.enabled && localAiBit != 0 {
            if model.localAiActivity & localAiBit != 0 {
                FxBodyNotice(text: AureaText.t("local_ai_processing"))
                    .accessibilityIdentifier("effects.local_ai.processing")
            } else if model.localAiActivity & (localAiBit << 2) != 0 {
                FxBodyNotice(text: AureaText.t("local_ai_failed"))
                    .accessibilityIdentifier("effects.local_ai.failed")
            }
        }
        if type == fxEffectTypeId("aurea.time.remap") {
            TimeRemapEffectEditor(enabled: effect.enabled).padding(.horizontal, 6).padding(.vertical, 4)
        }
        if type == fxEffectTypeId("aurea.distort.mesh_warp") {
            MeshWarpCardTools(effectId: effect.effectId, selected: meshSelected, onSelect: { selected = nil; pointStage.deactivate() })
                .padding(.horizontal, 6).padding(.vertical, 4)
        }
        if type == fxEffectTypeId("aurea.move.autobeat") {
            FxBodyNotice(text: AureaText.t("autobeat_hint"))
                .accessibilityIdentifier("effects.autobeat.hint")
            let sources = model.layers.filter { $0.kind == 1 || $0.kind == 3 }
            Menu(AureaText.t("autobeat_source")) {
                ForEach(sources) { source in
                    Button(source.name) { model.detectBeats(for: source) }
                }
            }
            .disabled(sources.isEmpty || model.importingMedia)
            .accessibilityIdentifier("effects.autobeat.source")
            .frame(minHeight: 44)
        }
        if type == fxEffectTypeId("aurea.distort.puppet") {
            PuppetCardTools(effectId: effect.effectId).padding(.horizontal, 6).padding(.vertical, 4)
        }
        if type == fxEffectTypeId("aurea.rig.face") {
            FaceRigCardTools(effectId: effect.effectId).padding(.horizontal, 6).padding(.vertical, 4)
        }
        // 1.2.0 (F9): Deformadores estilo Live2D (DeformerStage.swift).
        if type == fxEffectTypeId("aurea.rig.deformers") {
            DeformerCardTools(effectId: effect.effectId).padding(.horizontal, 6).padding(.vertical, 4)
        }
        if type == fxEffectTypeId("aurea.light.saber") { SaberCardTools(effectId: effect.effectId) }
        // Omega grid (0.3.5): "Controlado por" (nulo de controle) no topo do efeito da grade.
        if type == fxEffectTypeId("aurea.layout.grid_builder") { GridControlRow() }
    }

    /// "Variação" (o antigo `EffectPresetRow`) como SELETOR: sem opção marcada;
    /// escolher aplica o preset num passo de desfazer. Id `effects.variation.<efeito>`.
    @ViewBuilder private func variationRow(_ effect: EffectItem) -> some View {
        let presets = model.engine.effectPresets(effect.typeId)
        let studioLook = effect.typeId == fxColorStudioLookType
        let useCatalogNames = studioLook || effect.typeId == fxEffectTypeId("aurea.3d.explode")
        let labels = stride(from: 0, to: presets.count - 1, by: 2).map {
            useCatalogNames ? fxPresetName(effect.typeId, presets[$0], presets[$0 + 1]) : fxPresetLabel(presets[$0], presets[$0 + 1])
        }
        if !labels.isEmpty {
            choiceLayout(label: AureaText.t(studioLook ? "fx_studio_look_preset" : "om_fx_variation"), options: labels, current: -1,
                         segmented: labels.count <= 4 && labels.allSatisfy { $0.count <= 10 },
                         enabled: !locked, labelActive: false, tag: "effects.variation.\(effect.effectId)") { preset in
                guard let layer = model.primarySelection, !locked else { return }
                if model.engine.applyEffectPreset(UInt32(preset), effect: effect.effectId, forLayer: layer) { model.refreshModel(force: true) }
            }
        }
    }

    private func sectionTitle(_ section: FxSection, _ effect: EffectItem) -> String {
        let localSections = fxIsCopyLayoutEffect(effect.typeId) || effect.typeId == fxEffectTypeId("aurea.generate.particular")
        return localSections ? AureaText.t(section.key) : section.label
    }
    /// Uma seção do motor: cabeçalho (seta, título, interruptor) e, aberta, as linhas.
    /// Com a seção desligada, o motor manda os membros desabilitados.
    @ViewBuilder private func sectionView(_ section: FxSection, effect: EffectItem) -> some View {
        let id = effect.effectId
        let title = sectionTitle(section, effect)
        let toggleLabel = section.toggle.map { display($0, effectId: id).label } ?? title
        FxSectionHeader(title: title, open: section.open, count: section.params.count,
                        identifier: "effects.section.\(id).\(section.ordinal)",
                        toggleIdentifier: "effects.section.toggle.\(id).\(section.ordinal)",
                        toggleLabel: toggleLabel, toggleOn: section.toggle.map { $0.scalar >= 0.5 },
                        toggleEnabled: section.toggle.map { rowEnabled($0) } ?? true,
                        onOpen: { setSectionOpen(id, ordinal: section.ordinal, open: $0) },
                        onToggle: { value in
                            guard let toggle = section.toggle else { return }
                            choose(toggle, effect: id, component: 0, explicit: false)
                            writeComponent(toggle.index, effect: id, component: 0, value: value ? 1 : 0)
                        })
        if section.open {
            ForEach(section.params) { param in parameter(param, effect: id, disabledBy: toggleLabel) }
        }
    }

    // =========================================================================
    // P0-4 · AS LINHAS
    // =========================================================================

    /// Uma linha (com a dica ⓘ do motor acima), com o id que o ◆± usa para rolar.
    private func parameter(_ param: EffectParamItem, effect: UInt32, disabledBy: String?) -> some View {
        VStack(spacing: 0) {
            if !param.tip.isEmpty { FxTipRow(effectId: effect, index: param.index, text: param.tip) }
            parameterRow(param, effect: effect, disabledBy: disabledBy)
        }
        .id("fx.param.\(effect).\(param.index)")
    }

    @ViewBuilder private func parameterRow(_ param: EffectParamItem, effect: UInt32, disabledBy: String?) -> some View {
        let control = FxParamMath.controlFor(param.control, Int(param.type))
        switch Int(param.type) {
        case fxParamFloat, fxParamInt, fxParamAngle:
            // Otimização geral: a linha só se refaz quando o que ela MOSTRA muda (`FxRowGate`).
            FxRowGate(token: rowToken(param, effect: effect, disabledBy: disabledBy, vector: false)) {
                numberRow(param, effect: effect, control: control, disabledBy: disabledBy)
            }
            .equatable()
            .id(rowIdentity(effect, param.index))
        case fxParamPoint2D, fxParamPoint3D:
            FxRowGate(token: rowToken(param, effect: effect, disabledBy: disabledBy, vector: true)) {
                vectorRow(param, effect: effect, control: control, disabledBy: disabledBy)
            }
            .equatable()
            .id(rowIdentity(effect, param.index))
        case fxParamBool:
            boolRow(param, effect: effect, disabledBy: disabledBy)
        case fxParamEnum:
            choiceRow(param, effect: effect, disabledBy: disabledBy)
        case fxParamColor:
            colorRow(param, effect: effect, disabledBy: disabledBy)
        case fxParamCurve:
            if let layer = model.primarySelection {
                if fxIsPluginEffect(typeOf(effect)) || fxIsCopyLayoutEffect(typeOf(effect)) ||
                    (typeOf(effect) == fxEffectTypeId("aurea.generate.particular") && (59...60).contains(param.index)) {
                    CollapsibleCurveEditor(layer: layer, effect: effect, param: param.index, label: display(param, effectId: effect).label)
                } else {
                    ColorCurveEditor(layer: layer, effect: effect, param: param.index)
                }
            }
        case fxParamGradient:
            if let layer = model.primarySelection {
                GradientParamEditor(layer: layer, effect: effect, param: param.index, label: display(param, effectId: effect).label)
            }
        case fxParamTextureRef:
            if let layer = model.primarySelection {
                if typeOf(effect) == fxEffectTypeId("aurea.3d.part_texture") {
                    PartTextureImageRow(layer: layer, effect: effect)
                } else {
                    CubeLutImportRow(layer: layer, effect: effect)
                }
            }
        case fxParamLayerRef:
            layerRefRow(param, effect: effect)
        default:
            HStack(spacing: 0) {
                FxParamLabel(label: display(param, effectId: effect).label, height: FxParamMath.ROW_SMALL - 2 * FxParamMath.LABEL_MARGIN)
                    .padding(FxParamMath.LABEL_MARGIN)
                Text(AureaText.t("panel_ainda_nao_editavel_app")).font(.aurea(size: 12)).foregroundStyle(AureaColors.fxTipText)
                    .padding(.horizontal, 8)
                Spacer(minLength: 0)
            }
            .frame(height: FxParamMath.ROW_SMALL)
        }
    }

    /// Otimização geral: tudo o que `numberRow`/`vectorRow` mostram e que não vem só
    /// da identidade da linha (`rowIdentity`: projeto, composição, camada, efeito e
    /// índice). Igual ao da última vez = a linha não roda o corpo de novo; os
    /// toques dela leem o modelo e o estado na hora (`writeGuard`, `currentParam`).
    private func rowToken(_ param: EffectParamItem, effect: UInt32, disabledBy: String?, vector: Bool) -> FxRowToken {
        let component: Int
        let active: Int
        if vector {
            // O mesmo eixo de `vectorRow` (o escolhido, preso aos eixos da linha).
            let comps = Swift.min(Swift.max(fxComponentCount(Int(param.type)), 2), 3)
            let own = selected?.effect == effect && selected?.param == param.index
            component = own ? Swift.min(comps - 1, Swift.max(0, selected?.component ?? 0)) : 0
            active = own ? component : -1
        } else {
            component = 0
            active = selected == EffectParamSelection(effect: effect, param: param.index, component: 0) ? 1 : 0
        }
        return FxRowToken(param: param, typeId: typeOf(effect), active: active,
                          look: look(effect: effect, param: param.index, component: component),
                          expression: expressionLooks[param.index] ?? .none, locked: locked,
                          disabledBy: disabledBy, animV2: UiV2.shared.animV2)
    }

    /// NÚMERO (Float / Int / Ângulo): slider (51) ou régua (57), pelo controle do
    /// motor. Tudo na UNIDADE HUMANA (motor × escala); a escrita desfaz a escala e
    /// prende na faixa DIGITADA. Tocar no valor: teclado. Ids
    /// `effects.param.<e>.<i>.0` (linha), `effects.slider|ruler.<e>.<i>`.
    private func numberRow(_ param: EffectParamItem, effect: UInt32, control: Int, disabledBy: String?) -> AnyView {
        let d = display(param, effectId: effect)
        let key = EffectParamSelection(effect: effect, param: param.index, component: 0)
        let enabled = rowEnabled(param)
        let ok = writeGuard(effect)
        let lo = d.toDisplay(param.minValue), hi = d.toDisplay(param.maxValue)
        let shownLo = Swift.min(lo, hi), shownHi = Swift.max(lo, hi)
        // Duas faixas (EffectsPanel.kt): a régua/slider anda na do motor (minValue...maxValue);
        // o TECLADO aceita a digitada (hardMin...hardMax). A escrita prende só na digitada.
        let typedMin = Swift.min(param.hardMin, param.minValue), typedMax = Swift.max(param.hardMax, param.maxValue)
        let typedLo = d.toDisplay(typedMin), typedHi = d.toDisplay(typedMax)
        let step = displayStep(param, d)
        let def = d.toDisplay(param.defaultValue.first ?? 0)
        let shown = d.toDisplay(param.value.first ?? 0)
        let format: (Float) -> String = { comUnidade(numeroPtBr($0, casas: d.decimals), d.suffix) }
        let slider = control == FxParamControl.slider && shownLo.isFinite && shownHi.isFinite && shownHi > shownLo
        let rowH = slider ? FxParamMath.ROW_SLIDER : FxParamMath.ROW_RULER
        let boxH = rowH - 2 * FxParamMath.LABEL_MARGIN
        let off = disabledText(disabledBy)
        let isInt = Int(param.type) == fxParamInt
        let write: (Float) -> Void = { value in
            guard ok(), value.isFinite else { return }
            let core = Swift.min(typedMax, Swift.max(typedMin, d.toEngine(value)))
            writeComponent(param.index, effect: effect, component: 0, value: isInt ? core.rounded() : core)
        }
        let keypad: () -> Void = {
            choose(param, effect: effect, component: 0, explicit: false)
            // "50%" continua sendo 50 % do fim da RÉGUA (não do teto digitado).
            model.numericKeypad = KeypadRequest(title: d.label, value: shown, unit: d.suffix, min: Swift.min(typedLo, typedHi), max: Swift.max(typedLo, typedHi),
                                                decimals: d.decimals, percentBase: shownHi, onValue: write)
        }
        let begin: () -> Void = { choose(param, effect: effect, component: 0, explicit: false); model.beginGesture("ajustar " + d.label) }
        let turns: (turns: Int, rest: Float) = Int(param.type) == fxParamAngle ? FxParamMath.angleTurns(shown) : (turns: 0, rest: shown)
        // Toque duplo no nome volta ao padrão (um passo de desfazer, com háptico).
        let resetRow: () -> Void = {
            guard ok() else { return }
            model.beginGesture("redefinir " + d.label)
            writeVector(param.index, effect: effect, values: param.defaultValue)
            model.endGesture()
            UINotificationFeedbackGenerator().notificationOccurred(.success)
        }
        if bare {
            let whole: Float = isInt ? Swift.max(1, step) : step
            let tick: Float = slider ? FxParamMath.sliderRulerStep(min: shownLo, max: shownHi, step: whole) : step
            let place: Float = slider ? Swift.min(shownHi, Swift.max(shownLo, shown)) : shown
            let stops: [Float] = [def, slider ? d.toDisplay(param.origin) : 0].filter { $0.isFinite && $0 >= shownLo && $0 <= shownHi }
            let read: String = format(slider ? shown : turns.rest)
            let more: String? = !slider && turns.turns != 0 ? "\(turns.turns)× +" : nil
            let spoken: String = AureaText.t(slider ? "om_fx_slider" : "om_fx_ruler", d.label)
            let rulerTag: String = (slider ? "effects.slider." : "effects.ruler.") + "\(effect).\(param.index)"
            return AnyView(MinParam(label: d.label, value: read, tag: "effects.param.\(effect).\(param.index).0",
                                    selected: selected == key, enabled: enabled, look: look(effect: effect, param: param.index, component: 0),
                                    keyTag: "effects.key.\(effect).\(param.index)", expression: expressionLooks[param.index] ?? .none, aux: more,
                                    onKey: rowKey(param, effect: effect, component: 0),
                                    onLabel: { choose(param, effect: effect, component: 0, explicit: true) },
                                    onLabelLong: { paramMenu(param, effect: effect) },
                                    onLabelDouble: UiV2.shared.animV2 ? resetRow : nil, onValue: keypad) {
                FxRuler(value: place, step: tick, min: shownLo, max: shownHi, snaps: stops, enabled: enabled, identifier: rulerTag,
                        accessibilityLabel: spoken, accessibilityValue: enabled ? format(shown) : off, limits: slider,
                        onBegin: begin, onValue: write, onEnd: { model.endGesture() })
            })
        }
        return AnyView(HStack(spacing: 0) {
            FxParamLabel(label: d.label, height: boxH, active: selected == key, enabled: enabled,
                         keyframe: look(effect: effect, param: param.index, component: 0), expression: expressionLooks[param.index] ?? .none,
                         onTap: { choose(param, effect: effect, component: 0, explicit: true) },
                         onLongPress: { paramMenu(param, effect: effect) },
                         // UI v2 (teste): toque duplo no rótulo volta ao padrão (um passo de desfazer, com háptico).
                         onDoubleTap: UiV2.shared.animV2 ? resetRow : nil)
                .padding(FxParamMath.LABEL_MARGIN)
            if slider {
                AureaSlider(value: shown, min: shownLo, max: shownHi, origin: d.toDisplay(param.origin),
                            step: isInt ? Swift.max(1, step) : step, snaps: [def], enabled: enabled,
                            identifier: "effects.slider.\(effect).\(param.index)",
                            accessibilityLabel: AureaText.t("om_fx_slider", d.label),
                            accessibilityValue: enabled ? format(shown) : off,
                            onBegin: begin, onValue: write, onEnd: { model.endGesture() })
                    .frame(height: FxParamMath.ROW_RULER - 12)  // 1.0.8: o slider é régua
                FxValueBox(text: format(shown), height: boxH, enabled: enabled, onTap: keypad)
                    .padding(FxParamMath.LABEL_MARGIN)
            } else {
                FxRuler(value: shown, step: step, min: shownLo, max: shownHi,
                        snaps: [def, 0].filter { $0.isFinite && $0 >= shownLo && $0 <= shownHi },
                        enabled: enabled, identifier: "effects.ruler.\(effect).\(param.index)",
                        accessibilityLabel: AureaText.t("om_fx_ruler", d.label),
                        accessibilityValue: enabled ? format(shown) : off,
                        onBegin: begin, onValue: write, onEnd: { model.endGesture() })
                    .frame(height: boxH)
                FxValueBox(text: format(turns.rest), height: boxH, aux: turns.turns != 0 ? "\(turns.turns)× +" : nil,
                           enabled: enabled, onTap: keypad)
                    .padding(FxParamMath.LABEL_MARGIN)
            }
        }
        .frame(height: rowH)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("effects.param.\(effect).\(param.index).0"))
    }

    /// O ◆ da linha: escolhe o ajuste e marca (ou tira) o keyframe no cabeçote. Nulo = não anima.
    private func rowKey(_ param: EffectParamItem, effect: UInt32, component: Int) -> (() -> Void)? {
        guard param.flags & 1 != 0, fxComponentCount(Int(param.type)) > 0 else { return nil }
        return {
            choose(param, effect: effect, component: component, explicit: false)
            toggleKey(EffectParamSelection(effect: effect, param: param.index, component: component))
        }
    }

    /// PONTO / XYZ / ORIENTAÇÃO (57): rótulo · régua do eixo escolhido (agulha na
    /// cor do eixo) · caixas por eixo. 1º toque numa caixa escolhe o eixo; 2º toque
    /// no eixo já escolhido abre o teclado; TOQUE LONGO zera aquele componente
    /// (Point também). Orientação: α/β/γ e rótulo de 42. Ids
    /// `effects.vector.<e>.<i>` (linha), `.ruler` e `effects.axis.<e>.<i>.<c>`.
    private func vectorRow(_ param: EffectParamItem, effect: UInt32, control: Int, disabledBy: String?) -> AnyView {
        let d = display(param, effectId: effect)
        let orientation = control == FxParamControl.orientation
        let comps = Swift.min(Swift.max(fxComponentCount(Int(param.type)), 2), 3)
        let own = selected?.effect == effect && selected?.param == param.index
        let axis = own ? Swift.min(comps - 1, Swift.max(0, selected?.component ?? 0)) : 0
        let values = (0..<comps).map { d.toDisplay($0 < param.value.count ? param.value[$0] : 0) }
        let enabled = rowEnabled(param)
        let ok = writeGuard(effect)
        let lo = d.toDisplay(param.minValue), hi = d.toDisplay(param.maxValue)
        let typedMin = Swift.min(param.hardMin, param.minValue), typedMax = Swift.max(param.hardMax, param.maxValue)
        let typedLo = d.toDisplay(typedMin), typedHi = d.toDisplay(typedMax)
        let step = displayStep(param, d)
        let names = orientation ? ["α", "β", "γ"] : ["X", "Y", "Z"]
        let spoken = orientation ? [AureaText.t("om_fx_axis_pitch"), AureaText.t("om_fx_axis_yaw"), AureaText.t("om_fx_axis_roll")] : names
        let format: (Float) -> String = { comUnidade(numeroPtBr($0, casas: d.decimals), d.suffix) }
        let compact: (Float) -> String = { compactPropertyNumber($0, decimals: d.decimals) }
        let off = disabledText(disabledBy)
        let tag = "effects.vector.\(effect).\(param.index)"
        let write: (Int, Float) -> Void = { component, value in
            guard ok(), value.isFinite else { return }
            writeComponent(param.index, effect: effect, component: component, value: Swift.min(typedMax, Swift.max(typedMin, d.toEngine(value))))
        }
        // P2-2: um teclado com TODOS os eixos (uma aba por eixo), foco no tocado; o OK
        // grava o vetor inteiro num passo de desfazer (par do `FxVectorRow.keypad`).
        let keypad: (Int) -> Void = { component in
            choose(param, effect: effect, component: component, explicit: false)
            let fields = (0..<comps).map { c in
                KeypadField(label: names[c], initial: values[c],
                            defaultValue: d.toDisplay(c < param.defaultValue.count ? param.defaultValue[c] : 0),
                            min: Swift.min(typedLo, typedHi), max: Swift.max(typedLo, typedHi))
            }
            model.numericKeypad = KeypadRequest(title: d.label, value: values[component], unit: d.suffix,
                                                min: Swift.min(typedLo, typedHi), max: Swift.max(typedLo, typedHi),
                                                decimals: d.decimals, percentBase: Swift.max(lo, hi),
                                                onValue: { write(component, $0) },
                                                fields: fields, focus: component,
                                                onConfirmFields: { edits in
                guard ok(), edits.contains(where: { $0 != nil }), let current = currentParam(param.index) else { return }
                var next = Array((current.value + [0, 0, 0, 1]).prefix(4))
                for (c, edit) in edits.enumerated() where c < comps {
                    if let edit, edit.isFinite { next[c] = Swift.min(typedMax, Swift.max(typedMin, d.toEngine(edit))) }
                }
                model.beginGesture("ajustar " + d.label)
                writeVector(param.index, effect: effect, values: Array(next.prefix(comps)))
                model.endGesture()
            })
        }
        let zero: (Int) -> Void = { component in
            guard ok(), enabled else { return }
            choose(param, effect: effect, component: component, explicit: false)
            model.beginGesture("zerar " + names[component])
            write(component, 0)
            model.endGesture()
        }
        let tapAxis: (Int) -> Void = { component in
            if own && component == axis { keypad(component) } else { choose(param, effect: effect, component: component, explicit: true) }
        }
        if bare {
            let axes = AnyView(HStack(spacing: 0) {
                ForEach(0..<comps, id: \.self) { c in
                    MinAxis(name: names[c], text: compact(values[c]), on: c == axis, label: d.label + " · " + spoken[c],
                            spoken: enabled ? format(values[c]) : off, enabled: enabled, tag: "effects.axis.\(effect).\(param.index).\(c)",
                            onTap: { tapAxis(c) }, onLong: { zero(c) })
                        .accessibilityAction(named: AureaText.t("om_fx_axis_reset", spoken[c])) { zero(c) }
                }
            }.frame(maxHeight: .infinity).keepLtr())
            let low: Float = Swift.min(lo, hi), high: Float = Swift.max(lo, hi)
            let stops: [Float] = low <= 0 && high >= 0 ? [0] : []
            return AnyView(MinParam(label: d.label, tag: tag, selected: own, enabled: enabled,
                                    look: look(effect: effect, param: param.index, component: axis),
                                    keyTag: "effects.key.\(effect).\(param.index)", expression: expressionLooks[param.index] ?? .none,
                                    onKey: rowKey(param, effect: effect, component: axis),
                                    onLabel: { choose(param, effect: effect, component: axis, explicit: true) },
                                    onLabelLong: { paramMenu(param, effect: effect) }, values: axes) {
                FxRuler(value: values[axis], step: step, min: low, max: high, snaps: stops, enabled: enabled, identifier: tag + ".ruler",
                        accessibilityLabel: d.label + " · " + spoken[axis], accessibilityValue: enabled ? format(values[axis]) : off,
                        onBegin: { choose(param, effect: effect, component: axis, explicit: false); model.beginGesture("ajustar " + d.label) },
                        onValue: { write(axis, $0) }, onEnd: { model.endGesture() })
                    .id(axis)
            })
        }
        func box(_ component: Int, letter: String?) -> FxAxisBox {
            FxAxisBox(text: compact(values[component]), color: fxAxisColor(component), active: own && component == axis,
                      enabled: enabled, letter: letter, accessibilityLabel: d.label + " · " + spoken[component],
                      accessibilityValue: enabled ? format(values[component]) : off,
                      resetLabel: AureaText.t("om_fx_axis_reset", spoken[component]),
                      identifier: "effects.axis.\(effect).\(param.index).\(component)",
                      onTap: { tapAxis(component) }, onLongPress: { zero(component) })
        }
        return AnyView(HStack(spacing: 0) {
            FxParamLabel(label: d.label, height: orientation ? 42 : FxParamMath.ROW_RULER - 12, active: own, enabled: enabled,
                         keyframe: look(effect: effect, param: param.index, component: axis), expression: expressionLooks[param.index] ?? .none,
                         onTap: { choose(param, effect: effect, component: axis, explicit: true) },
                         onLongPress: { paramMenu(param, effect: effect) })
                .padding(FxParamMath.LABEL_MARGIN)
            // Uma régua por eixo: trocar de eixo encerra o gesto (e o arremesso) do anterior.
            FxRuler(value: values[axis], step: step, min: Swift.min(lo, hi), max: Swift.max(lo, hi),
                    snaps: [Float(0)].filter { $0 >= Swift.min(lo, hi) && $0 <= Swift.max(lo, hi) },
                    needle: fxAxisColor(axis), enabled: enabled, identifier: tag + ".ruler",
                    accessibilityLabel: d.label + " · " + spoken[axis],
                    accessibilityValue: enabled ? format(values[axis]) : off,
                    onBegin: { choose(param, effect: effect, component: axis, explicit: false); model.beginGesture("ajustar " + d.label) },
                    onValue: { write(axis, $0) }, onEnd: { model.endGesture() })
                .frame(height: FxParamMath.ROW_RULER - 12)
                .id(axis)
            // Números e letras dos eixos sempre da esquerda para a direita.
            Group {
                if comps == 2 && control == FxParamControl.point {
                    VStack(spacing: 0) {
                        ForEach(0..<2, id: \.self) { component in
                            HStack(spacing: 0) {
                                Text(names[component] + ":").font(.aurea(size: PanelMetrics.note)).foregroundStyle(AureaColors.fxAxisLabel)
                                    .frame(width: 18, alignment: .leading)
                                box(component, letter: nil)
                            }
                            // 1.0.8: folgas de 4 (antes 7) na linha mais baixa.
                            .padding(.top, component == 0 ? 4 : 1)
                            .padding(.bottom, component == 0 ? 1 : 4)
                            .frame(maxHeight: .infinity)
                        }
                    }
                    .frame(width: 60 + 18)  // 0.3.4 painéis: par do `FxRow.AxisColumn + 18` do Android
                    .padding(.trailing, FxParamMath.LABEL_MARGIN)
                } else {
                    HStack(spacing: 2) {
                        ForEach(0..<comps, id: \.self) { component in box(component, letter: names[component]).frame(width: 36) }
                    }
                    .frame(height: FxParamMath.ROW_RULER - 12)
                    .padding(.trailing, FxParamMath.LABEL_MARGIN)
                }
            }
            .keepLtr()
        }
        .frame(height: FxParamMath.ROW_RULER)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(tag))
    }

    /// INTERRUPTOR (38): padding 8 · rótulo em TEXTO SIMPLES (sem chip e sem ◆, como
    /// a referência) · interruptor. Tocar no texto escolhe o parâmetro; segurar abre
    /// o menu do parâmetro (extra do AUREA). Id `effects.toggle.<e>.<i>`.
    private func boolRow(_ param: EffectParamItem, effect: UInt32, disabledBy: String?) -> AnyView {
        let d = display(param, effectId: effect)
        let enabled = rowEnabled(param)
        let ok = writeGuard(effect)
        let on = param.scalar >= 0.5
        let chosen = selected?.effect == effect && selected?.param == param.index
        let off = disabledText(disabledBy)
        if bare {
            return AnyView(MinLine(label: d.label, selected: chosen, enabled: enabled, look: look(effect: effect, param: param.index, component: 0),
                                   keyTag: "effects.key.\(effect).\(param.index)", expression: expressionLooks[param.index] ?? .none,
                                   onKey: rowKey(param, effect: effect, component: 0),
                                   onLabel: { choose(param, effect: effect, component: 0, explicit: true) },
                                   onLabelLong: { paramMenu(param, effect: effect) }) {
                AureaToggle(checked: on, enabled: enabled) { value in
                    choose(param, effect: effect, component: 0, explicit: false)
                    guard ok() else { return }
                    writeComponent(param.index, effect: effect, component: 0, value: value ? 1 : 0)
                }
                .accessibilityLabel(d.label)
                .accessibilityValue(enabled ? AureaText.t(on ? "common_on" : "common_off") : off)
                .accessibilityIdentifier("effects.toggle.\(effect).\(param.index)")
            })
        }
        return AnyView(HStack(spacing: 0) {
            Text(d.label)
                .font(.aurea(size: 14))
                .foregroundStyle(!enabled ? AureaColors.fxDisabledText : chosen ? AureaColors.accent : AureaColors.text)
                .lineLimit(2)
                .truncationMode(.tail)
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
                .onTapGesture { if enabled { choose(param, effect: effect, component: 0, explicit: true) } }
                .onLongPressGesture(minimumDuration: 0.5) { if enabled { paramMenu(param, effect: effect) } }
                .accessibilityHidden(true)
            AureaToggle(checked: on, enabled: enabled) { value in
                choose(param, effect: effect, component: 0, explicit: false)
                guard ok() else { return }
                writeComponent(param.index, effect: effect, component: 0, value: value ? 1 : 0)
            }
            .accessibilityLabel(d.label)
            .accessibilityValue(enabled ? AureaText.t(on ? "common_on" : "common_off") : off)
            .accessibilityIdentifier("effects.toggle.\(effect).\(param.index)")
        }
        .padding(.horizontal, 8)
        .frame(height: FxParamMath.ROW_SMALL))
    }

    /// ESCOLHA (38): rótulo 10 (até 75, margem 15) · botões segmentados de 27,5
    /// (estilo do motor `enumSegmented`) ou caixa suspensa (`enumDropdown`) que abre
    /// o menu ancorado. Índice arredondado e preso. Ids `effects.choice.<e>.<i>[.<k>]`.
    @ViewBuilder private func choiceRow(_ param: EffectParamItem, effect: UInt32, disabledBy: String?) -> some View {
        let d = display(param, effectId: effect)
        let enabled = rowEnabled(param)
        let ok = writeGuard(effect)
        // 1.0.2: opção paga sem o AureaHyper (Retime óptico › Neural (IA)) leva o cadeado.
        let type = typeOf(effect)
        let rawOptions: [String] = {
            if type == fxEffectTypeId("aurea.generate.particular") && param.index == 52 {
                return ["particle_continuous", "particle_form_grid", "particle_burst", "particle_path"].map { AureaText.t($0) }
            }
            if fxIsCopyLayoutEffect(type) && (param.index == 1 || param.index == 5) {
                return ["copies_line", "copies_grid", "copies_ring", "copies_scatter"].map { AureaText.t($0) }
            }
            if type == fxEffectTypeId("aurea.transition.ink_bloom") && param.index == 1 {
                return ["ink_mark", "ink_reveal", "ink_erase"].map { AureaText.t($0) }
            }
            return enumOptions(param)
        }()
        let options = rawOptions.enumerated().map { i, o in
            HyperEffectGate.optionLocked(typeId: type, param: param.index, value: Float(i)) ? o + " 🔒" : o
        }
        let top = Swift.max(0, options.count - 1)
        let current = param.scalar.isFinite ? Int(param.scalar.rounded().clamped(to: 0...Float(top))) : 0
        let chosen = selected?.effect == effect && selected?.param == param.index
        let segmented = param.enumStyle == FxParamControl.enumSegmented
            || (param.enumStyle == 0 && options.count <= 4 && options.allSatisfy { $0.count <= 10 })
        if type == fxEffectTypeId("aurea.generate.particular") && param.index == 48 {
            ParticleShapeField(current: current, enabled: enabled, tag: "effects.choice.\(effect).\(param.index)") { shape in
                guard ok() else { return }
                choose(param, effect: effect, component: 0, explicit: false)
                writeComponent(param.index, effect: effect, component: 0, value: Float(shape))
            }
        } else {
            choiceLayout(label: d.label, options: options, current: current, segmented: segmented, enabled: enabled,
                            labelActive: chosen, tag: "effects.choice.\(effect).\(param.index)",
                            disabledState: enabled ? nil : disabledText(disabledBy),
                            onLabel: { choose(param, effect: effect, component: 0, explicit: true) },
                            onLabelLong: { paramMenu(param, effect: effect) },
                            look: bare ? look(effect: effect, param: param.index, component: 0) : .none,
                            onKey: rowKey(param, effect: effect, component: 0)) { index in
            choose(param, effect: effect, component: 0, explicit: false)
            guard ok() else { return }
            if HyperEffectGate.optionLocked(typeId: type, param: param.index, value: Float(index)) {
                model.toast = AureaText.t("hyper_option_locked")
                model.hyperOptionSubscriptionOnly = false
                model.hyperOptionPrompt = true
                return
            }
                writeComponent(param.index, effect: effect, component: 0, value: Float(index))
            }
        }
    }

    /// A montagem da linha de escolha (também a da "Variação", sem opção vigente: `current` < 0).
    private func choiceLayout(label: String, options: [String], current: Int, segmented: Bool, enabled: Bool,
                              labelActive: Bool, tag: String, disabledState: String? = nil,
                              onLabel: (() -> Void)? = nil, onLabelLong: (() -> Void)? = nil,
                              look: KeyframeLook = .none, onKey: (() -> Void)? = nil,
                              onPick: @escaping (Int) -> Void) -> AnyView {
        if bare {
            return AnyView(MinLine(label: label, selected: labelActive, enabled: enabled, look: look, keyTag: tag + ".key",
                                   onKey: onKey, onLabel: onLabel, onLabelLong: onLabelLong) {
                MinChoice(options: options, selected: current, enabled: enabled, tag: tag, label: label, onPick: onPick)
            }
            .accessibilityValue(disabledState ?? ""))
        }
        return AnyView(HStack(spacing: 0) {
            Text(label)
                .font(.aurea(size: PanelMetrics.label))  // 0.3.4 painéis: antes 10
                .foregroundStyle(!enabled ? AureaColors.fxDisabledText : labelActive ? AureaColors.accent : AureaColors.text)
                .lineLimit(2)
                .truncationMode(.tail)
                .frame(maxWidth: FxParamMath.LABEL_W, alignment: .leading)
                .contentShape(Rectangle())
                .onTapGesture { if enabled { onLabel?() } }
                .onLongPressGesture(minimumDuration: 0.5) { if enabled { onLabelLong?() } }
                .accessibilityHidden(true)
            Spacer().frame(width: 15)
            if segmented {
                FxSegmented(options: options, selected: current, enabled: enabled, identifier: tag, label: label, onSelect: onPick)
            } else {
                FxDropdownBox(text: options.indices.contains(current) ? options[current] : "—", options: options, selected: current,
                              enabled: enabled, tag: tag, label: label, onPick: onPick)
            }
        }
        .padding(.leading, 8)
        .padding(.trailing, FxParamMath.LABEL_MARGIN)
        .frame(height: FxParamMath.ROW_SMALL)
        .accessibilityElement(children: .contain)
        .accessibilityValue(disabledState ?? ""))
    }

    /// COR (38): rótulo 75 · "R G B" 10 em `fxColorText` · amostra 24,5 (alvo 44)
    /// que abre o seletor; a folha inteira = UM passo de desfazer.
    private func colorRow(_ param: EffectParamItem, effect: UInt32, disabledBy: String?) -> AnyView {
        let d = display(param, effectId: effect)
        let enabled = rowEnabled(param)
        let shownColor = AureaColorSpace.engineToDisplay(param.value)
        let rgb = (0..<3).map { index -> String in
            let v = index < shownColor.count && shownColor[index].isFinite ? shownColor[index].clamped(to: 0...1) : 0
            return String(Int((v * 255).rounded()))
        }.joined(separator: " ")
        let chosen = selected?.effect == effect && selected?.param == param.index
        let off = disabledText(disabledBy)
        if bare {
            return AnyView(MinLine(label: d.label, selected: chosen, enabled: enabled, look: look(effect: effect, param: param.index),
                                   keyTag: "effects.key.\(effect).\(param.index)", expression: expressionLooks[param.index] ?? .none,
                                   onKey: rowKey(param, effect: effect, component: 0),
                                   onLabel: { choose(param, effect: effect, component: 0, explicit: true) },
                                   onLabelLong: { paramMenu(param, effect: effect) }) {
                GeometryReader { geo in
                    Button { openColor(param, effect: effect, label: d.label, frame: geo.frame(in: .global)) } label: {
                        AureaColorSwatch(color: color(param.value))
                            .frame(width: 26, height: 26).clipShape(Circle())
                            .overlay(Circle().stroke(AureaColors.onImage.opacity(0.22), lineWidth: 1))
                            .frame(width: 48, height: 44, alignment: .trailing).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle())
                    .disabled(!enabled)
                    .accessibilityLabel(d.label)
                    .accessibilityValue(enabled ? rgb : off)
                    .accessibilityIdentifier("effects.color.\(effect).\(param.index)")
                }
                .frame(width: 48, height: 44)
            })
        }
        return AnyView(HStack(spacing: 0) {
            FxParamLabel(label: d.label, height: FxParamMath.ROW_SMALL - 2 * FxParamMath.LABEL_MARGIN, active: chosen, enabled: enabled,
                         keyframe: look(effect: effect, param: param.index), expression: expressionLooks[param.index] ?? .none,
                         onTap: { choose(param, effect: effect, component: 0, explicit: true) },
                         onLongPress: { paramMenu(param, effect: effect) })
                .padding(FxParamMath.LABEL_MARGIN)
            Text(rgb)
                .font(.aurea(size: PanelMetrics.note).monospacedDigit())
                .foregroundStyle(enabled ? AureaColors.fxColorText : AureaColors.fxDisabledText)
                .lineLimit(1)
                .padding(.horizontal, 8)
                .keepLtr()
                .frame(maxWidth: .infinity, alignment: .leading)
            // Bug #9a: a amostra ancora o balão do seletor — o embutido, com o CONTA-GOTAS ao
            // vivo do palco (tocar na prévia escolhe a cor-chave do Chroma Key). Sem âncora abria
            // a tela cheia, que não tem conta-gotas; ela continua no "Mais cores" do balão.
            GeometryReader { geo in
                Button {
                    openColor(param, effect: effect, label: d.label, frame: geo.frame(in: .global))
                } label: {
                    AureaColorSwatch(color: color(param.value))
                        .frame(width: 30, height: 30)  // 0.3.4 painéis: antes 24,5
                        .clipShape(RoundedRectangle(cornerRadius: 3))
                        .overlay(RoundedRectangle(cornerRadius: 3).stroke(AureaColors.fxLowSurface, lineWidth: 0.5))
                        .padding(.trailing, 6)
                        .frame(width: 44, height: FxParamMath.ROW_SMALL, alignment: .trailing)
                        .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle())
                .disabled(!enabled)
                .accessibilityLabel(d.label)
                .accessibilityValue(enabled ? rgb : off)
                .accessibilityIdentifier("effects.color.\(effect).\(param.index)")
            }
            .frame(width: 44, height: FxParamMath.ROW_SMALL)
        }
        .frame(height: FxParamMath.ROW_SMALL))
    }

    /// O seletor de cor preso à amostra; a folha inteira = UM passo de desfazer.
    private func openColor(_ param: EffectParamItem, effect: UInt32, label: String, frame f: CGRect) {
        let owner = model.primarySelection
        choose(param, effect: effect, component: 0, explicit: false)
        model.beginGesture("cor")
        // 0.4.5: o conta-gotas pega a cor que ENTRA no efeito (o fundo verde antes
        // do Chroma Key tirá-lo), na camada do painel. Par do FxColorRow.
        model.colorSheet = ColorSheetRequest(title: label,
            initial: AureaColorSpace.engineToDisplay(param.value),
            anchor: CGRect(x: f.minX, y: f.midY - 15, width: f.width, height: 30),
            sampleLayer: owner ?? 0, sampleEffect: Int32(bitPattern: effect), onChange: { r, g, b, a in
                guard model.primarySelection == owner else { return }
                writeVector(param.index, effect: effect, values: AureaColorSpace.displayToEngine(r, g, b, a))
            }, onDone: { model.endGesture() })
    }

    /// Outra camada ("Camada de áudio"): o menu lista as camadas da composição; o
    /// motor recebe o ÍNDICE da camada (−1 = nenhuma).
    private func layerRefRow(_ param: EffectParamItem, effect: UInt32) -> AnyView {
        let d = display(param, effectId: effect)
        let type = typeOf(effect)
        let kinds = Self.fxLayerKinds(type: type, index: param.index)
        let noMap = AureaText.t(kinds != nil ? "fxo_none_2" : "afx_layer_none")
        let currentName = layerRefName(param, fallback: noMap)
        let options = model.layers.filter { layer in
            layer.id != model.primarySelection && (kinds?.contains(Int(layer.kind)) ?? true) &&
                fxAcceptsLayer(param.flags, kind: layer.kind)
        }
        if bare {
            return AnyView(MinLine(label: d.label, selected: selected?.effect == effect && selected?.param == param.index, enabled: !locked,
                                   onLabel: { selected = EffectParamSelection(effect: effect, param: param.index, component: 0) },
                                   onLabelLong: { paramMenu(param, effect: effect) }) {
                Menu {
                    Button(noMap) { writeLayerRef(param.index, effect: effect, layerIndex: -1) }
                    ForEach(options) { layer in
                        Button(layer.name.isEmpty ? "#\(fxLayerIndex(layer.id))" : layer.name) {
                            writeLayerRef(param.index, effect: effect, layerIndex: fxLayerIndex(layer.id))
                        }
                    }
                } label: {
                    HStack(spacing: 6) {
                        Text(currentName).font(minFont(true, 13)).foregroundStyle(AureaColors.text).lineLimit(1)
                        CupertinoGlyph.text(CupertinoGlyph.ChevronDown, size: 11, color: AureaColors.muted)
                    }
                    .frame(minHeight: MinDims.key).contentShape(Rectangle())
                }
                .disabled(locked)
                .accessibilityLabel(d.label)
                .accessibilityValue(currentName)
                .accessibilityIdentifier("effects.layer_ref.\(effect).\(param.index)")
            })
        }
        return AnyView(HStack(spacing: 0) {
            FxParamLabel(label: d.label, height: FxParamMath.ROW_SMALL - 2 * FxParamMath.LABEL_MARGIN,
                         onTap: { selected = EffectParamSelection(effect: effect, param: param.index, component: 0) },
                         onLongPress: { paramMenu(param, effect: effect) })
                .padding(FxParamMath.LABEL_MARGIN)
            Spacer(minLength: 0)
            Menu {
                Button(noMap) { writeLayerRef(param.index, effect: effect, layerIndex: -1) }
                ForEach(options) { layer in
                    Button(layer.name.isEmpty ? "#\(fxLayerIndex(layer.id))" : layer.name) {
                        writeLayerRef(param.index, effect: effect, layerIndex: fxLayerIndex(layer.id))
                    }
                }
            } label: {
                Text(currentName).font(.aurea(size: 13)).foregroundStyle(AureaColors.accent).lineLimit(1)
                    .padding(.horizontal, 8).frame(minHeight: FxParamMath.ROW_SMALL)
            }
            .disabled(locked)
            .accessibilityLabel(d.label)
            .accessibilityValue(currentName)
            .accessibilityIdentifier("effects.layer_ref.\(effect).\(param.index)")
        }
        .frame(height: FxParamMath.ROW_SMALL))
    }
    /// Parâmetros que só servem com certos tipos de camada (os números são o LayerKind do
    /// motor). Nulo = qualquer camada, e "nenhuma" quer dizer a própria. Par do `layerKindsFor` do Android.
    private static func fxLayerKinds(type: UInt32, index: UInt32) -> Set<Int>? {
        if type == fxEffectTypeId("aurea.color.area_deep_light") || type == fxEffectTypeId("aurea.ai.depth_field_reference") ||
            type == fxEffectTypeId("aurea.ai.fog_3d") { return [1, 2] }
        // Só um objeto 3D tem superfície para receber as cópias.
        if type == fxEffectTypeId("aurea.3d.scatter_surface") { return [10] }
        // O campo de força só mexe em objetos 3D.
        if type == fxEffectTypeId("aurea.3d.force_field") { return [10] }
        // O foco precisa de um lugar na cena: som, ajuste e câmera não têm.
        if type == fxEffectTypeId("aurea.camera.motion"), index == 9 { return [1, 2, 4, 5, 6, 9, 10, 11, 12] }
        return nil
    }
    private func layerRefName(_ param: EffectParamItem, fallback: String) -> String {
        let chosen = Int(param.scalar.rounded())
        guard chosen >= 0, let layer = model.layers.first(where: { fxLayerIndex($0.id) == chosen }), !layer.name.isEmpty else {
            return fallback
        }
        return layer.name
    }
    private func writeLayerRef(_ index: UInt32, effect: UInt32, layerIndex: Int) {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        selected = EffectParamSelection(effect: effect, param: index, component: 0)
        model.engine.setEffect(effect, forLayer: layer, paramIndex: index, value: Float(layerIndex))
        model.commitPendingCommands(); model.refreshSelectedLayer()
    }
    private func enumOptions(_ param: EffectParamItem) -> [String] {
        if !param.enumLabels.isEmpty { return param.enumLabels }
        let span = param.maxValue - param.minValue
        let count = span.isFinite ? Swift.max(1, Swift.min(256, Int(span.clamped(to: 0...255).rounded()) + 1)) : 1
        return (0..<count).map { String($0 + 1) }
    }
    private func look(effect: UInt32, param: UInt32, component: Int? = nil) -> KeyframeLook {
        guard let layer = model.primarySelection else { return .none }
        let keys = (model.keysForLayer(layer) ?? []).filter { $0.property == 31 && $0.effectIndex == effect && $0.paramIndex / 4 == param && (component == nil || $0.paramIndex % 4 == UInt32(component!)) }
        return keys.contains(where: { $0.time == model.localPlayhead }) ? .keyHere : keys.isEmpty ? .none : .animated
    }

    // =========================================================================
    // P0-5 · OS MENUS
    // =========================================================================

    /// O ⋮ do efeito aberto (ordem da referência): Detalhes do efeito · Restaurar
    /// padrão · Duplicar · Copiar efeito · Colar configurações do efeito (só com UM
    /// efeito do MESMO tipo copiado). Depois, "Mais do AUREA": Expressão do
    /// parâmetro escolhido · Salvar como preset do efeito · Preset Turbulência dinâmica.
    private func effectMenuEntries(_ effect: EffectItem) -> [MenuEntry] {
        let id = effect.effectId
        let entry = model.effectCatalog.first { $0.typeId == effect.typeId }
        var items: [MenuEntry] = [
            .item(AureaText.t("om_fx_menu_details"), enabled: entry != nil, tag: "effects.menu.details") { about = entry },
            .item(AureaText.t("om_fx_menu_reset_defaults"), enabled: !locked, tag: "effects.menu.reset") { reset(effect) },
            .item(AureaText.t("common_duplicate"), enabled: !locked, tag: "effects.menu.duplicate") {
                model.duplicateEffect(id)
                if !bare { close(animated: true) }
            },
            .item(AureaText.t("om_fx_menu_copy_effect"), tag: "effects.menu.copy") {
                if let layer = model.primarySelection { model.engine.copyEffect(id, fromLayer: layer) }
            },
        ]
        let clipboardType = model.clipboardEffectType
        if clipboardType != 0 && clipboardType == effect.typeId {
            items.append(.item(AureaText.t("om_fx_menu_paste_settings"), enabled: !locked, tag: "effects.menu.paste_settings") {
                model.pasteEffectSettings(id)
            })
        }
        items.append(.divider)
        items.append(.header(AureaText.t("om_fx_more_from_aurea")))
        if let chosen = selected, chosen.effect == id, openId == id, let param = currentParam(chosen.param),
           param.flags & 1 != 0, fxComponentCount(Int(param.type)) > 0 {
            items.append(.item(AureaText.t("fx_param_expression", display(param, effectId: id).label), tag: "effects.menu.expression") {
                openExpression()
            })
        }
        items.append(.item(AureaText.t("om_fx_menu_save_preset"), tag: "effects.menu.save_preset") { saveDialog(effect: id) })
        let reference = effect.typeId == fxEffectTypeId("aurea.distort.turbulent_displace_reference")
        if reference || effect.typeId == fxEffectTypeId("aurea.distort.turbulence") {
            items.append(.item(AureaText.t("app_preset_fx_turbulence"), enabled: !locked, tag: "effects.menu.turbulence") {
                applyTurbulencePreset(effect, reference: reference)
            })
        }
        return items
    }

    /// O copiar do trilho: o efeito aberto, todos, e o que dá para colar agora.
    private func copyEntries() -> [MenuEntry] {
        let own: [MenuEntry] = openEffect.map { effectMenuEntries($0) } ?? []
        var items: [MenuEntry] = pick(["copy"], from: own)
        if tabbed { items.append(contentsOf: listMenuEntries().prefix(2)) }
        items.append(contentsOf: pick(["paste_settings"], from: own))
        return items
    }

    /// O ⋯ do trilho: as opções do efeito aberto.
    private func effectOptionEntries() -> [MenuEntry] {
        var items: [MenuEntry] = []
        let list = shown
        if let at = list.firstIndex(where: { $0.effectId == openId }) {
            let effect = list[at]
            if tabbed {
                if at > 0 {
                    items.append(.item(AureaText.t("amin_move_before"), enabled: !locked, tag: "effects.menu.before") { move(effect, toListIndex: at - 1) })
                }
                if at < list.count - 1 {
                    items.append(.item(AureaText.t("amin_move_after"), enabled: !locked, tag: "effects.menu.after") { move(effect, toListIndex: at + 1) })
                }
            }
            items.append(contentsOf: effectMenuEntries(effect))
            items.append(.item(AureaText.t("amin_effect_remove"), enabled: !locked, destructive: true, tag: "effects.menu.remove") {
                pointStage.deactivate()
                model.removeEffectWithUndo(effect.effectId)
            })
            // O que mais se usa em cima; copiar e colar têm botão próprio. Par do Android.
            let top: [MenuEntry] = pick(["duplicate", "save_preset", "expression", "reset", "turbulence"], from: items)
            let rest: [MenuEntry] = pick(["before", "after", "details"], from: items)
            let title: MenuEntry = .header(displayName(effect))
            var ordered: [MenuEntry] = [title]
            ordered.append(contentsOf: top)
            ordered.append(.divider)
            ordered.append(contentsOf: rest)
            ordered.append(.divider)
            ordered.append(contentsOf: pick(["remove"], from: items))
            return ordered
        }
        return []
    }

    /// O ⋮ da barra de cima: vale para todos os efeitos da camada.
    private func allEffectsEntries() -> [MenuEntry] {
        let title: MenuEntry = .header(AureaText.t("amin_all_effects"))
        return [title] + listMenuEntries()
    }

    private func pick(_ tags: [String], from items: [MenuEntry]) -> [MenuEntry] {
        tags.compactMap { tag in
            items.first { entry in
                if case .row(let item) = entry { return item.tag == "effects.menu." + tag }
                return false
            }
        }
    }

    /// O ⋯ da lista (coluna esquerda, inativo com os controles abertos): Copiar
    /// efeitos · Colar efeito(s) — desabilitados sem conteúdo — · Ligar/Desligar
    /// todos · Criar efeito… · Meus efeitos · Importar efeitos de projeto….
    private func listMenuEntries() -> [MenuEntry] {
        let effects = shown
        let anyOn = effects.contains(where: \.enabled)
        let clipboardType = model.clipboardEffectType
        let hasClipboard = model.engine.clipboardState & 4 != 0
        return [
            .item(AureaText.t("amin_copy_all_effects"), enabled: !effects.isEmpty, tag: "effects.list.copy") {
                if let layer = model.primarySelection { model.engine.copyEffects(layer) }
            },
            .item(AureaText.t(clipboardType != 0 ? "om_fx_list_paste_one" : "panel_colar_efeitos"),
                  enabled: hasClipboard && !locked, tag: "effects.list.paste") { pasteEffects() },
            .divider,
            .item(AureaText.t(anyOn ? "panel_desligar_todos" : "panel_ligar_todos"), enabled: !effects.isEmpty && !locked,
                  tag: "effects.list.toggle_all") { toggleAllEffects() },
            .item(AureaText.t("fx_custom_create") + "…", enabled: !effects.isEmpty, tag: "effects.list.create") { saveDialog(effect: nil) },
            .item(AureaText.t("fx_custom_library"), tag: "effects.list.library") {
                model.presetsOpenKind = "efeitos"; model.openPanel(.presets)
            },
            .item(AureaText.t("am_import_action"), tag: "effects.list.import") {
                DocumentImportPicker.present(types: [.data, .xml, .zip]) { urls in amPick = urls?.first }
            },
        ]
    }

    /// "Criar efeito…" (todos os efeitos da camada como preset de efeitos) ou
    /// "Salvar como preset do efeito" (só este): o nome num diálogo claro.
    private func saveDialog(effect: UInt32?) {
        guard let layer = model.primarySelection else { return }
        let title = AureaText.t(effect != nil ? "om_fx_menu_save_preset" : "fx_custom_create")
        AureaPopupPresenter.shared.presentDialog { close in
            FxSaveEffectDialog(title: title, onSave: { name in
                guard layer == model.primarySelection else { return true }
                if let effect { model.saveEffectPreset(effectId: effect, name: name); return true }
                let json = model.engine.savePreset(layer, kind: 0, name: name, parts: 3)
                guard !json.isEmpty, let saved = model.storeEffectPreset(name: name, json: json) else {
                    model.toast = AureaText.t("msg_nao_foi_possivel_salvar_o_preset"); return false
                }
                model.toast = AureaText.t("msg_preset_salvo", saved)
                return true
            }, onDismiss: close)
        }
    }

    /// "Preset Turbulência dinâmica" (⋮ do Turbulência): quantidade e tamanho 15,
    /// complexidade 1 e evolução por expressão `time*6`.
    private func applyTurbulencePreset(_ effect: EffectItem, reference: Bool) {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        let evolution: UInt32 = reference ? 5 : 3
        // Arrays com tipo próprio: no ternário o Swift inferia (UInt32, Int) para (evolution, 0).
        let referenceValues: [(UInt32, Float)] = [(0, 0), (1, 15), (2, 15), (4, 1), (evolution, 0), (8, 0)]
        let classicValues: [(UInt32, Float)] = [(0, 15), (1, 15), (2, 1), (evolution, 0), (4, 0), (5, 0), (6, 0)]
        let values: [(UInt32, Float)] = reference ? referenceValues : classicValues
        model.beginGesture("Preset Turbulência dinâmica")
        for (param, value) in values {
            model.engine.setEffect(effect.effectId, forLayer: layer, paramIndex: param, value: value)
        }
        let error = model.engine.setExpression(layer, property: 31, effect: effect.effectId, param: evolution * 4, source: "time*6")
        model.endGesture(); model.refreshModel(force: true)
        if !error.isEmpty { model.toast = error }
    }

    /// Segurar o rótulo (extra do AUREA): Redefinir · Expressão, com o valor padrão.
    private func paramMenu(_ param: EffectParamItem, effect: UInt32) {
        let d = display(param, effectId: effect)
        var actions: [SheetAction] = [SheetAction(AureaText.t("panel_redefinir"), enabled: !locked) {
            model.beginGesture("redefinir parâmetro"); writeVector(param.index, effect: effect, values: param.defaultValue); model.endGesture()
        }]
        if param.flags & 1 != 0 && fxComponentCount(Int(param.type)) > 0 {
            actions.append(SheetAction(AureaText.t("panel_expressao_3c65")) {
                selected = EffectParamSelection(effect: effect, param: param.index, component: 0); openExpression()
            })
        }
        model.actionSheet = ActionSheetRequest(title: d.label, message: AureaText.t("fx_default_value", defaultText(param, d)), actions: actions)
    }
    /// O valor padrão como a linha mostraria ("100%", "0°", "Ligado", a opção).
    private func defaultText(_ param: EffectParamItem, _ d: FxParamDisplay) -> String {
        let v = param.defaultValue
        switch Int(param.type) {
        case fxParamBool:
            return AureaText.t((v.first ?? 0) >= 0.5 ? "common_on" : "common_off")
        case fxParamEnum:
            let options = enumOptions(param)
            let index = Int((v.first ?? 0).rounded())
            return options.indices.contains(index) ? options[index] : String(index + 1)
        case fxParamColor:
            let rgba = AureaColorSpace.engineToDisplay(v)
            return "RGB " + (0..<3).map { String(Int((rgba[$0].clamped(to: 0...1) * 255).rounded())) }.joined(separator: " ")
        case fxParamPoint2D, fxParamPoint3D:
            return (0..<fxComponentCount(Int(param.type))).map {
                comUnidade(numeroPtBr(d.toDisplay($0 < v.count ? v[$0] : 0), casas: d.decimals), d.suffix)
            }.joined(separator: " × ")
        default:
            return comUnidade(numeroPtBr(d.toDisplay(v.first ?? 0), casas: d.decimals), d.suffix)
        }
    }

    // =========================================================================
    // Coluna esquerda: keyframe, curva, expressão
    // =========================================================================

    private func keyframeTapped() {
        if remapEffect != nil {
            guard canAnimate, let layer = model.primarySelection else { return }
            let keys = selectedTrack
            if let index = keys.firstIndex(where: { $0.time == model.localPlayhead }) {
                if keys.count > 2 { model.engine.removeTimeRemap(layer, index: UInt32(index)) }
            } else {
                _ = model.engine.editTimeRemap(layer, index: -1, time: Int64(model.localPlayhead), value: 0, interpolation: -1)
            }
            model.refreshModel(force: true)
            return
        }
        toggleSelectedKey()
        // P1-5: o corpo rola até a linha do parâmetro escolhido.
        if !meshSelected, let s = railSelection, s.effect == openId {
            scrollParam = s.param
            scrollToken += 1
        }
    }
    private func refreshExpressions() {
        guard let layer = model.primarySelection, let effect = openId else { expressionLooks = [:]; return }
        var looks: [UInt32: ExpressionLook] = [:]
        for param in model.effectParams where param.flags & 1 != 0 {
            var result = ExpressionLook.none
            for component in 0..<fxComponentCount(Int(param.type)) {
                let info = model.engine.expression(layer, property: 31, effect: effect, param: param.index * 4 + UInt32(component))
                guard (info["exists"] as? NSNumber)?.boolValue == true else { continue }
                if !(info["error"] as? String ?? "").isEmpty { result = .error; break }
                result = (info["enabled"] as? NSNumber)?.boolValue == true ? .ok : result == .ok ? .ok : .off
            }
            looks[param.index] = result
        }
        expressionLooks = looks
    }
    private func toggleSelectedKey() {
        if meshSelected, let effect = openId, let layer = model.primarySelection, model.selectedLayer?.locked != true {
            if model.engine.meshWarpToggleKey(layer, effect: Int32(truncatingIfNeeded: effect)) {
                MeshWarpStageState.shared.revision += 1; model.refreshModel(force: true)
            }
            return
        }
        if let selection = railSelection { toggleKey(selection) }
    }
    private func toggleKey(_ selection: EffectParamSelection) {
        guard let param = currentParam(selection.param), let layer = model.primarySelection,
              model.selectedLayer?.locked != true, param.flags & 1 != 0 else { return }
        let here = (model.keysForLayer(layer) ?? []).filter { $0.property == 31 && $0.effectIndex == selection.effect && $0.paramIndex / 4 == param.index && $0.time == model.localPlayhead }
        model.beginGesture("keyframe de efeito")
        if here.isEmpty {
            for component in 0..<fxComponentCount(Int(param.type)) {
                model.engine.keyParameter(layer, property: 31, effect: selection.effect, param: param.index * 4 + UInt32(component), time: model.localPlayhead, value: component < param.value.count ? param.value[component] : 0)
            }
        } else {
            for key in here { model.engine.editTrackKey(layer, property: 31, effect: key.effectIndex, param: key.paramIndex, time: key.time, action: 1, value: key.value, targetTime: key.time, interpolation: key.interpolation, handles: []) }
        }
        model.endGesture(); model.commitPendingCommands(); model.refreshModel(force: true)
    }
    /// Segurar ◆ com keyframe no quadro: apaga TODAS as marcas do parâmetro, um passo.
    private func deleteAllKeys() {
        guard let selection = railSelection, let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        let keys = (model.keysForLayer(layer) ?? []).filter { $0.property == 31 && $0.effectIndex == selection.effect && $0.paramIndex / 4 == selection.param }
        guard !keys.isEmpty else { return }
        model.beginGesture("apagar keyframes")
        for key in keys {
            model.engine.editTrackKey(layer, property: 31, effect: key.effectIndex, param: key.paramIndex, time: key.time, action: 1, value: key.value, targetTime: key.time, interpolation: key.interpolation, handles: [])
        }
        model.endGesture(); model.commitPendingCommands(); model.refreshModel(force: true)
    }
    private func updateTimelineFocus() {
        if let layer = loadedLayer, layer == model.primarySelection, let effect = openId {
            if locked { model.hideTimelineEffectEditor(layer, effect: effect, owner: timelineEditorOwner) }
            else { model.showTimelineEffectEditor(layer, effect: effect, remap: remapEditing, owner: timelineEditorOwner) }
        }
        if remapEffect != nil {
            model.timelineFocus = [TimelineTrack(property: 30)]
        } else if meshSelected, let effect = openId {
            model.timelineFocus = [TimelineTrack(property: 44, effect: effect, param: 0)]
        } else if let layer = model.primarySelection, let effect = openId, puppet.layer == layer,
           puppet.effect >= 0, UInt32(puppet.effect) == effect,
           model.effects.contains(where: { $0.effectId == effect && $0.typeId == PuppetStageState.type }),
           puppet.editing || selected == nil {
            let pins = model.puppetPins(layer, effect: puppet.effect)
            let active = stride(from: 0, to: pins.count, by: 4).compactMap { index -> Int? in
                guard index + 3 < pins.count, pins[index].isFinite, pins[index] >= 0, pins[index] <= 31 else { return nil }
                let pin = Int(pins[index]); return Float(pin) == pins[index] ? pin : nil
            }
            let chosen = active.contains(puppet.selected) ? [puppet.selected] : active
            if puppet.tab == 3 && puppet.param >= 0 {
                // 1.1.6: o parâmetro do rig escolhido mostra a trilha do valor dele.
                model.timelineFocus = [TimelineTrack(property: 31, effect: effect, param: UInt32(PuppetRigOp.rigValueParam(puppet.param) * 4))]
            } else {
                model.timelineFocus = chosen.flatMap { pin -> [TimelineTrack] in
                    let position = UInt32(PuppetRigOp.pinPositionParam(pin) * 4)
                    var keys = [TimelineTrack(property: 31, effect: effect, param: position), TimelineTrack(property: 31, effect: effect, param: position + 1)]
                    if puppet.bendPins.contains(pin) {
                        keys.append(TimelineTrack(property: 31, effect: effect, param: UInt32(PuppetRigOp.pinAngleParam(pin) * 4)))
                    }
                    return keys
                }
            }
        } else {
            model.timelineFocus = selected.map { [TimelineTrack(property: 31, effect: $0.effect, param: $0.param * 4 + UInt32($0.component))] } ?? []
        }
    }
    private func openCurve() {
        let track = selectedTrack
        guard track.count >= 2 else { return }
        let index = Swift.min(track.count - 2, track.lastIndex(where: { $0.time <= model.localPlayhead }) ?? 0)
        let key = track[index]
        if remapEffect != nil {
            model.openCurve(property: 30, effect: UInt32.max, param: 0, time: key.time)
            return
        }
        guard let selected = railSelection else { return }
        model.openCurve(property: 31, effect: selected.effect, param: selected.param * 4 + UInt32(selected.component), time: key.time)
    }
    private func openExpression() {
        guard let selected, let param = selectedParam, let layer = model.primarySelection, canAnimate else { return }
        let d = display(param, effectId: selected.effect)
        let tracks = (0..<fxComponentCount(Int(param.type))).map { ExpressionTrack(property: 31, effect: selected.effect, param: param.index * 4 + UInt32($0)) }
        model.expressionSheet = ExpressionRequest(layer: layer, label: d.label, tracks: tracks, scale: d.scale, unit: d.suffix)
    }

    // =========================================================================
    // Escrita
    // =========================================================================

    // Same EditorStore contract: editing one axis creates only its component key.
    private func writeComponent(_ index: UInt32, effect: UInt32, component: Int, value: Float) {
        guard value.isFinite, let layer = model.primarySelection, model.selectedLayer?.locked != true,
              let param = currentParam(index), param.flags & 16 == 0 else { return }
        let count = fxComponentCount(Int(param.type))
        guard component >= 0 && component < count else { return }
        if param.animated {
            model.engine.keyParameter(layer, property: 31, effect: effect, param: index * 4 + UInt32(component), time: model.localPlayhead, value: value)
        } else if count == 1 { model.engine.setEffect(effect, forLayer: layer, paramIndex: index, value: value) }
        else {
            var vector = Array((param.value + [0, 0, 0, 1]).prefix(4)); vector[component] = value
            model.engine.setEffectColor(effect, forLayer: layer, paramIndex: index, r: vector[0], g: vector[1], b: vector[2], a: vector[3])
        }
        model.commitPendingCommands(); model.refreshSelectedLayer()
    }
    /// O vetor INTEIRO num comando só (cor, ponto, reset). Um `writeComponent`
    /// por componente relia o parâmetro entre um e outro — e a leitura logo
    /// depois de escrever ainda vinha com o valor antigo, então o último
    /// comando (velho R, G, B + novo A) desfazia a cor escolhida.
    private func writeVector(_ index: UInt32, effect: UInt32, values: [Float]) {
        guard let layer = model.primarySelection, let param = currentParam(index), model.selectedLayer?.locked != true,
              param.flags & 16 == 0, values.allSatisfy(\.isFinite) else { return }
        let count = Swift.min(fxComponentCount(Int(param.type)), values.count)
        guard count > 1 else {
            if let first = values.first { writeComponent(index, effect: effect, component: 0, value: first) }
            return
        }
        var vector = Array((param.value + [0, 0, 0, 1]).prefix(4))
        for component in 0..<count { vector[component] = values[component] }
        if param.animated {
            for component in 0..<count {
                model.engine.keyParameter(layer, property: 31, effect: effect, param: index * 4 + UInt32(component), time: model.localPlayhead, value: vector[component])
            }
        } else {
            model.engine.setEffectColor(effect, forLayer: layer, paramIndex: index, r: vector[0], g: vector[1], b: vector[2], a: vector[3])
        }
        model.commitPendingCommands(); model.refreshSelectedLayer()
    }
    private func color(_ values: [Float]) -> Color {
        let v = Array((values + [0, 0, 0, 1]).prefix(4))
        return Color(.sRGBLinear, red: Double(v[0]), green: Double(v[1]), blue: Double(v[2]), opacity: Double(v[3]))
    }
    private func enable(_ effect: EffectItem, _ on: Bool) {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        model.mutate { $0.setEffect(effect.effectId, forLayer: layer, enabled: on) }; model.refreshSelectedLayer()
    }
    /// Move para a posição `index` da LISTA; com decorações de Borda e sombra na
    /// pilha, o índice do motor é o do efeito que ocupa aquela posição.
    private func move(_ effect: EffectItem, toListIndex index: Int) {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        let list = shown.map(\.effectId)
        guard list.indices.contains(index) else { return }
        let full = model.engine.effects(forLayer: layer).compactMap { ($0["effectId"] as? NSNumber)?.uint32Value }
        let destination = full.firstIndex(of: list[index]) ?? index
        model.mutate { $0.moveEffect(effect.effectId, inLayer: layer, to: UInt32(destination)) }; model.refreshSelectedLayer()
    }
    private func remove(_ effect: EffectItem) {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        if openId == effect.effectId || overlayId == effect.effectId { closeNow() }
        model.mutate { $0.removeEffect(effect.effectId, fromLayer: layer) }
        model.refreshSelectedLayer()
    }
    /// RESTAURAR PADRÃO: todos os parâmetros ao padrão no cabeçote, um passo de desfazer.
    private func reset(_ effect: EffectItem) {
        guard let layer = model.primarySelection else { return }
        model.loadParams(layerId: layer, effectId: effect.effectId)
        let params = model.effectParams
        model.beginGesture("redefinir efeito")
        for param in params where param.flags & 16 == 0 && fxComponentCount(Int(param.type)) > 0 {
            writeVector(param.index, effect: effect.effectId, values: param.defaultValue)
        }
        model.endGesture(); model.refreshSelectedLayer()
    }
    /// Mostra a tela cheia "Adicionar efeito" (apresentada pela raiz do editor);
    /// no editor embutido, o painel Efeitos.
    private func showAdd() {
        guard tabbed else { model.openPanel(.effects); return }
        guard model.primarySelection != nil, model.effectSearch == nil else { return }
        let selection = model.editingSelection
        let project = model.projectGeneration
        let composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        let group = model.groupInnerSelection
        model.effectSearch = EffectSearchRequest(
            prefs: prefs, sorted: fxPickerEntries(model, layerHasAudio: hasAudio), onPick: pick,
            onFavorite: { entry in _ = prefs.toggleFavorite(entry.typeId) }, browse: true,
            onTool: { tool in fxOpenEffectTool(tool, in: model) },
            targetsAreCurrent: { [weak model] in
                guard let model else { return false }
                return model.editingSelection == selection && model.projectGeneration == project &&
                    (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition &&
                    model.groupInnerSelection == group
            }, tries: bare)
    }
    /// Adiciona ao fim da pilha das camadas selecionadas.
    private func pick(_ entry: EffectCatalogItem) {
        let targets = model.editingLayers.filter { model.editingSelection.contains($0.id) && !$0.locked }
        guard model.started, pendingPick != entry.typeId else { return }
        guard !targets.isEmpty else {
            model.toast = AureaText.t(model.editingSelection.isEmpty ? "edt_cmd_select_layer" : "sh_layers_locked_unlock_to_edit")
            return
        }
        if let layer = model.primarySelection { model.seenEffectIds[layer] = Set(shown.map(\.effectId)) }
        pendingPick = entry.typeId
        prefs.addRecent(entry.typeId)
        model.addCatalogEffect(entry.typeId, layers: targets.map(\.id))
        model.refreshModel(force: true)
    }
}

/// Um grupo de ajustes sem caixas: uma aba de texto e as linhas dela.
private struct FxMinPage: Identifiable {
    let id: String
    let title: String
    let rows: [EffectParamItem]
    /// O interruptor da seção (ele mesmo nunca fica "desligado por").
    var toggle: UInt32? = nil
    var disabledBy: String? = nil
}

/// A fileira saiu da tela? Fora da árvore (lista preguiçosa) também conta como saiu.
/// Onde está cada linha da pilha. Fora do estado do SwiftUI: rolar não refaz o painel.
private final class FxTrailRows {
    /// No espaço do conteúdo (para saber qual linha o dedo segurou).
    var slots: [UInt32: CGRect] = [:]
    /// Na tela, rolando.
    var live: [UInt32: CGRect] = [:]
    /// Onde a linha erguida estava quando o dedo a segurou.
    var from: CGFloat?
}

private struct FxTrailSpeech: ViewModifier {
    let name: String
    let open: Bool
    let state: String
    let card: String
    let onTap: () -> Void
    func body(content: Content) -> some View {
        content
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t(open ? "fxui_a11y_section_collapse" : "fxui_a11y_section_expand", name))
            .accessibilityValue(state)
            .accessibilityAddTraits(open ? [.isButton, .isSelected] : .isButton)
            .accessibilityAction(.default, onTap)
            .accessibilityIdentifier("effects.expand." + card)
    }
}

private struct FxTrailActions: ViewModifier {
    let remove: String
    var onBefore: (() -> Void)? = nil
    var onAfter: (() -> Void)? = nil
    var onRemove: (() -> Void)? = nil
    func body(content: Content) -> some View {
        content
            .modifier(FxNamedAction(name: AureaText.t("amin_move_before"), action: onBefore))
            .modifier(FxNamedAction(name: AureaText.t("amin_move_after"), action: onAfter))
            .modifier(FxNamedAction(name: remove, action: onRemove))
    }
}

private struct FxNamedAction: ViewModifier {
    let name: String
    let action: (() -> Void)?
    @ViewBuilder func body(content: Content) -> some View {
        if let action { content.accessibilityAction(named: name, action) } else { content }
    }
}

/// O fundo do "+ Adicionar efeito": `fxLowSurface`, pressionado `fxListSurface`.
private struct FxAddRowStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .aureaPicked(AureaSkin.on && !configuration.isPressed, Capsule(), idle: idle(configuration.isPressed))
    }

    private func idle(_ pressed: Bool) -> Color {
        if AureaSkin.on { return AureaColors.brandDeep }
        return pressed ? AureaColors.surfaceHigh : AureaColors.accentDim
    }
}

/// Uma caixa de aviso dentro do corpo (efeito sem ajustes, IA local…).
private struct FxBodyNotice: View {
    let text: String
    @Environment(\.aureaMin) private var bare
    @Environment(\.minTrail) private var trail
    var body: some View {
        Text(text)
            .font(.aurea(size: 12))
            .foregroundStyle(AureaColors.fxTipText)
            .fixedSize(horizontal: false, vertical: true)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.vertical, 8).padding(.horizontal, bare && !trail ? MinDims.side : 8)
    }
}

/// Cor do eixo (X `fxAxisX`, Y texto, Z `fxAxisZ`).
func fxAxisColor(_ component: Int) -> Color {
    component == 0 ? AureaColors.fxAxisX : component == 2 ? AureaColors.fxAxisZ : AureaColors.text
}

/// Caixa de UM eixo: fundo `fxLowSurface` (ativa/pressionada `fxSunken`), raio 4,
/// número na cor do eixo (8–13); `letter` (XYZ / α β γ) embaixo, 10.
private struct FxAxisBox: View {
    let text: String
    let color: Color
    let active: Bool
    let enabled: Bool
    let letter: String?
    let accessibilityLabel: String
    let accessibilityValue: String
    let resetLabel: String
    let identifier: String
    let onTap: () -> Void
    let onLongPress: () -> Void
    @State private var pressed = false

    var body: some View {
        ZStack(alignment: .bottom) {
            Text(text)
                .font(.aurea(size: PanelMetrics.fieldValue).monospacedDigit())
                .minimumScaleFactor(8.0 / PanelMetrics.fieldValue)
                .lineLimit(1)
                .foregroundStyle(enabled ? color : AureaColors.fxDisabledText)
                .padding(.bottom, letter != nil ? 10 : 0)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            if let letter {
                Text(letter).font(.aurea(size: PanelMetrics.note)).foregroundStyle(AureaColors.fxAxisLabel).padding(.bottom, 1)
            }
        }
        .padding(.horizontal, 3)
        .background((active || pressed) && enabled ? AureaColors.fxSunken : AureaColors.fxLowSurface,
                    in: RoundedRectangle(cornerRadius: 4))
        .contentShape(Rectangle())
        .onTapGesture { if enabled { onTap() } }
        .onLongPressGesture(minimumDuration: 0.5, maximumDistance: 10, perform: {
            if enabled { onLongPress() }
        }, onPressingChanged: { down in pressed = down && enabled })
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(accessibilityLabel)
        .accessibilityValue(active ? accessibilityValue + " · " + AureaText.t("om_fx_axis_hint") : accessibilityValue)
        .accessibilityAddTraits(.isButton)
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityAction { if enabled { onTap() } }
        .accessibilityAction(named: resetLabel) { if enabled { onLongPress() } }
        .accessibilityIdentifier(identifier)
    }
}

/// O nome do preset para salvar: "Criar efeito…" (todos) ou "Salvar como preset
/// do efeito" (só um). Até 60 letras; vazio não salva. Ids `effects.save`,
/// `effects.save.confirm` e `dialog.field` (iguais no Android).
private struct FxSaveEffectDialog: View {
    let title: String
    /// Salva com o nome; verdadeiro = pode fechar.
    let onSave: (String) -> Bool
    let onDismiss: () -> Void
    @State private var name = ""
    @FocusState private var focused: Bool
    private var trimmed: String { name.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        AureaDialog(title: title, actions: [
            DialogAction(AureaText.t("fx_custom_cancel"), role: .negative),
            DialogAction(AureaText.t("fx_custom_save"), role: .positive, enabled: !trimmed.isEmpty, dismiss: false,
                         tag: "effects.save.confirm") { save() },
        ], onDismiss: onDismiss, tag: "effects.save", content: AnyView(field))
        .onAppear { focused = true }
    }

    private var field: some View {
        AureaDialogField(text: $name, placeholder: AureaText.t("fx_custom_name"), tag: "dialog.field", focus: $focused) { save() }
            .onChange(of: name) { value in if value.count > 60 { name = String(value.prefix(60)) } }
    }

    private func save() {
        guard !trimmed.isEmpty else { return }
        if onSave(trimmed) { onDismiss() }
    }
}

/// Quantos dedos tocam a tela agora (o "dois dedos = 1/10" das réguas). Um
/// reconhecedor PASSIVO na janela: nunca reconhece, não cancela nem atrasa toque
/// nenhum e reconhece junto com todos os outros.
@MainActor final class FxTouchCounter: NSObject, UIGestureRecognizerDelegate {
    static let shared = FxTouchCounter()
    private(set) var count = 0
    private weak var window: UIWindow?

    func install() {
        guard window == nil else { return }
        let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
        guard let target = scenes.flatMap({ $0.windows }).first(where: { $0.isKeyWindow }) ?? scenes.first?.windows.first else { return }
        let recognizer = FxTouchCountRecognizer(target: nil, action: nil)
        recognizer.onCount = { [weak self] value in self?.count = value }
        recognizer.cancelsTouchesInView = false
        recognizer.delaysTouchesBegan = false
        recognizer.delaysTouchesEnded = false
        recognizer.delegate = self
        target.addGestureRecognizer(recognizer)
        window = target
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool { true }
}

private final class FxTouchCountRecognizer: UIGestureRecognizer {
    var onCount: ((Int) -> Void)?
    private var down = Set<UITouch>()

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        down.formUnion(touches)
        onCount?(down.count)
    }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) { lift(touches) }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) { lift(touches) }
    private func lift(_ touches: Set<UITouch>) {
        down.subtract(touches)
        onCount?(down.count)
        if down.isEmpty { state = .failed }
    }
    override func reset() {
        down.removeAll()
        onCount?(0)
    }
}

/// "Trocar textura 3D": a imagem da galeria que cobre a parte (par do Android,
/// EffectsPanel.kt `PartTextureImageRow`).
@MainActor
private struct PartTextureImageRow: View {
    let layer: Int64
    let effect: UInt32
    @EnvironmentObject private var model: AureaModel
    @State private var picking = false
    @State private var filename = ""
    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(AureaText.t("fxl_image") + " · " + (filename.isEmpty ? AureaText.t("fx3d_image_none") : filename))
                .font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).lineLimit(1)
            Button(AureaText.t(filename.isEmpty ? "fx3d_image_pick" : "shape3d_image_change")) { picking = true }
                .frame(maxWidth: .infinity, minHeight: 44)
                .accessibilityIdentifier("effect.part_texture.pick")
        }
        .padding(.horizontal, FxParamMath.LABEL_MARGIN).padding(.vertical, 4)
        .onAppear { filename = model.engine.effectImageName(effect, forLayer: layer) }
        .onChange(of: model.effects) { _ in filename = model.engine.effectImageName(effect, forLayer: layer) }
        .onChange(of: model.status.modelRevision) { _ in filename = model.engine.effectImageName(effect, forLayer: layer) }
        .sheet(isPresented: $picking) {
            ShellMediaPicker(selectionLimit: 1, filter: .images) { items in
                picking = false
                if let (url, _) = items.first { model.setEffectImage(layer, effect: effect, url: url) }
            }
        }
    }
}

@MainActor
/// Interno (0.3.0): a aba "Mais" do Ajustar (modo de edição) usa o mesmo importador.
struct CubeLutImportRow: View {
    let layer: Int64
    let effect: UInt32
    @EnvironmentObject private var model: AureaModel
    /// O .cube escolhido (DocumentImportPicker: o `.fileImporter` aninhado não abria).
    @State private var lutPick: URL?
    @State private var busy = false
    @State private var filename = ""
    private var palette: Bool { model.effects.first { $0.effectId == effect }?.typeId == fxEffectTypeId("aurea.color.palettize") }
    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            if !filename.isEmpty {
                Text(filename).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).lineLimit(1)
            }
            Button(AureaText.t(palette ? "palette_import" : busy ? "lut_importing" : "lut_import")) {
                // O mesmo importador serve o LUT (.cube) e a paleta do Palettize.
                let types: [UTType] = palette
                    ? [.png, .jpeg, UTType(filenameExtension: "gpl") ?? .data, UTType(filenameExtension: "hex") ?? .data, .data]
                    : [UTType(filenameExtension: "cube") ?? .data, .data]
                DocumentImportPicker.present(types: types) { urls in lutPick = urls?.first }
            }
                .frame(maxWidth: .infinity, minHeight: 44).disabled(busy)
                .accessibilityIdentifier("effect.lut.import")
        }
        .onAppear { filename = model.engine.colorLutName(layer, effect: effect) }
        .onChange(of: model.effects) { _ in filename = model.engine.colorLutName(layer, effect: effect) }
        .onChange(of: lutPick) { picked in
            guard let url = picked else { return }
            lutPick = nil
            let isPalette = ["png", "jpg", "jpeg", "gpl", "hex"].contains(url.pathExtension.lowercased())
            guard isPalette || url.pathExtension.lowercased() == "cube" else { model.toast = AureaText.t(palette ? "palette_invalid" : "lut_invalid"); return }
            busy = true
            let engine = model.engine
            let targetLayer = layer, targetEffect = effect
            let operation = model.beginProjectOperation()
            let root = AureaPaths.documents.appendingPathComponent("LUTs", isDirectory: true)
            DispatchQueue.global(qos: .userInitiated).async {
                let scoped = url.startAccessingSecurityScopedResource()
                defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                let folder = root.appendingPathComponent(UUID().uuidString, isDirectory: true)
                let copy = folder.appendingPathComponent(url.lastPathComponent)
                var success = false
                do {
                    try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                    guard FileManager.default.createFile(atPath: copy.path, contents: nil) else { throw CocoaError(.fileWriteUnknown) }
                    let input = try FileHandle(forReadingFrom: url)
                    defer { try? input.close() }
                    let output = try FileHandle(forWritingTo: copy)
                    defer { try? output.close() }
                    var total = 0
                    while let chunk = try input.read(upToCount: 65536), !chunk.isEmpty {
                        total += chunk.count
                        guard total <= 32 * 1024 * 1024 else { throw CocoaError(.fileReadTooLarge) }
                        try output.write(contentsOf: chunk)
                    }
                    success = engine.importColorLut(targetLayer, effect: targetEffect, path: copy.path) == 0
                } catch { success = false }
                if !success { try? FileManager.default.removeItem(at: folder) }
                let imported = success
                DispatchQueue.main.async {
                    model.endProjectOperation(operation)
                    busy = false
                    filename = engine.colorLutName(targetLayer, effect: targetEffect)
                    model.refreshModel(force: true)
                    model.toast = AureaText.t(isPalette ? (imported ? "palette_imported" : "palette_invalid") : (imported ? "lut_imported" : "lut_invalid"))
                }
            }
        }
    }
}
/// Otimização geral: o que decide o desenho de uma linha de número/vetor (`rowToken`).
private struct FxRowToken: Equatable {
    let param: EffectParamItem
    let typeId: UInt32
    /// Número: 1 = linha escolhida. Vetor: o eixo escolhido, -1 = outra linha.
    let active: Int
    let look: KeyframeLook
    let expression: ExpressionLook
    let locked: Bool
    let disabledBy: String?
    let animV2: Bool
}

/// Otimização geral: com centenas de parâmetros abertos, cada publicação do modelo
/// (cabeçote, status) refazia o corpo de TODAS as linhas. Atrás deste portão, a
/// linha só roda o corpo quando o `token` muda; o conteúdo é montado só aqui dentro.
private struct FxRowGate<Content: View>: View, Equatable {
    let token: FxRowToken
    @ViewBuilder let content: () -> Content

    var body: some View { content() }

    nonisolated static func == (lhs: FxRowGate, rhs: FxRowGate) -> Bool { lhs.token == rhs.token }
}

private struct EffectParamSelection: Identifiable, Equatable {
    let effect: UInt32
    let param: UInt32
    let component: Int
    var id: String { "\(effect):\(param):\(component)" }
}
private struct EffectCardFrames: PreferenceKey {
    static var defaultValue: [UInt32: CGRect] = [:]
    static func reduce(value: inout [UInt32: CGRect], nextValue: () -> [UInt32: CGRect]) { value.merge(nextValue(), uniquingKeysWith: { _, next in next }) }
}
/// As linhas de efeito no espaço do CONTEÚDO da lista (não mudam ao rolar).
private struct EffectRowSlots: PreferenceKey {
    static var defaultValue: [UInt32: CGRect] = [:]
    static func reduce(value: inout [UInt32: CGRect], nextValue: () -> [UInt32: CGRect]) { value.merge(nextValue(), uniquingKeysWith: { _, next in next }) }
}

// =============================================================================
// 0.4.4 (bug #4, iOS): os gestos da LISTA de efeitos no UIKit.
//
// Relato desde a 0.3.4: "depois de 6 ou 7 efeitos não dá mais para rolar o
// painel nem chegar em 'Adicionar efeito'". Cada linha tinha três gestos do
// SwiftUI — `DragGesture` simultâneo (deslizar para apagar) na linha inteira,
// `LongPressGesture` → `DragGesture(minimumDistance: 0)` (erguer) e um
// `highPriorityGesture` no ≡ — e, no iOS 18+, os gestos do SwiftUI são
// reconhecedores do UIKit que disputam o toque com o pan do UIScrollView da
// lista. Com poucos efeitos tudo cabe e ninguém nota; quando a lista passa da
// altura do painel, o pan da rolagem perdia o dedo e o "+ Adicionar efeito"
// ficava fora de alcance. A 0.3.6 tornou o erguer simultâneo e não bastou.
//
// Agora a lista só tem toques simples (abrir, 👁, adicionar) no SwiftUI e os três
// arrastos são reconhecedores do UIKit presos ao PRÓPRIO UIScrollView, com a regra
// explícita (a mesma do Android: `FxSwipeToDelete`, `reorderHandle`,
// `reorderLongPress`):
//  - pan: só começa se o dedo pousou numa linha de efeito E o movimento é
//    horizontal (deslizar) ou vertical a partir do ≡ (reordenar). Senão falha na
//    hora e a rolagem segue — o pan da rolagem espera só essa decisão;
//  - toque longo (0,4 s, dedo quieto até 4 pt): convive com a rolagem até erguer;
//    erguido, a rolagem para (e `scrollDisabled(dragId != nil)` a segura);
//  - o fim (soltar ou cancelar) é SEMPRE entregue pelo UIKit — o `onEnded` que o
//    SwiftUI pulava quando a rolagem tomava o toque não existe mais.
// =============================================================================
@MainActor final class FxListGestures: NSObject, UIGestureRecognizerDelegate {
    private enum Mode { case idle, swipe, grip, lift }
    /// Larguras do ≡ e do 👁 no fim da linha (`EffectsView.listRow`).
    static let gripWidth: CGFloat = 32
    static let eyeWidth: CGFloat = 44

    /// Lidos a cada toque (o SwiftUI troca os fechos a cada desenho da lista).
    var enabled: () -> Bool = { false }
    var rtl = false
    /// A linha de efeito sob o ponto (coordenadas da sonda = conteúdo da lista).
    var hit: (CGPoint) -> (id: UInt32, frame: CGRect)? = { _ in nil }
    /// (efeito, deslocamento desde o início, terminou).
    var onSwipe: (UInt32, CGFloat, Bool) -> Void = { _, _, _ in }
    var onReorder: (UInt32, CGFloat, Bool) -> Void = { _, _, _ in }

    private weak var probe: UIView?
    private weak var scroll: UIScrollView?
    private var pan: UIPanGestureRecognizer?
    private var press: UILongPressGestureRecognizer?
    private var mode = Mode.idle
    private var target: UInt32?
    private var origin = CGPoint.zero

    /// Prende os reconhecedores ao UIScrollView mais próximo acima da sonda.
    func attach(_ view: UIView) {
        probe = view
        guard view.window != nil else { detach(); return }
        var ancestor = view.superview
        while let current = ancestor, !(current is UIScrollView) { ancestor = current.superview }
        guard let found = ancestor as? UIScrollView else { return }
        if found === scroll, self.pan?.view === found, self.press?.view === found { return }
        detach()
        let newPan = UIPanGestureRecognizer(target: self, action: #selector(panned(_:)))
        newPan.maximumNumberOfTouches = 1
        newPan.delegate = self
        let newPress = UILongPressGestureRecognizer(target: self, action: #selector(pressed(_:)))
        newPress.minimumPressDuration = 0.4
        newPress.allowableMovement = FxParamMath.TOUCH_SLOP * FxParamMath.SLIDER_SLOP_FRACTION
        newPress.delegate = self
        found.addGestureRecognizer(newPan)
        found.addGestureRecognizer(newPress)
        pan = newPan
        press = newPress
        scroll = found
    }

    /// Solta os reconhecedores; um gesto em curso termina (no próximo giro: quem
    /// chama pode estar no meio de uma atualização do SwiftUI).
    func detach() {
        if let pan { pan.view?.removeGestureRecognizer(pan) }
        if let press { press.view?.removeGestureRecognizer(press) }
        pan = nil
        press = nil
        scroll = nil
        finish(deferred: true)
    }

    /// A sonda saiu de vez: solta os reconhecedores; um gesto em curso termina
    /// (adiado) e os fechos voltam a não fazer nada.
    func release() {
        detach()
        enabled = { false }
        hit = { _ in nil }
        onSwipe = { _, _, _ in }
        onReorder = { _, _, _ in }
    }

    private var tracking: Bool {
        let live: (UIGestureRecognizer?) -> Bool = { recognizer in
            recognizer.map { $0.state == .began || $0.state == .changed } ?? false
        }
        return live(pan) || live(press)
    }

    /// (no ≡, no 👁) para um ponto da linha; o fim da linha troca de lado em RTL.
    private func zone(_ point: CGPoint, _ frame: CGRect) -> (grip: Bool, eye: Bool) {
        let fromEnd = rtl ? point.x - frame.minX : frame.maxX - point.x
        return (fromEnd <= Self.gripWidth, fromEnd > Self.gripWidth && fromEnd <= Self.gripWidth + Self.eyeWidth)
    }

    /// Para a rolagem que estivesse começando (o pan dela perde o dedo de agora).
    private func stopScrolling() {
        guard let recognizer = scroll?.panGestureRecognizer, recognizer.isEnabled else { return }
        recognizer.isEnabled = false
        recognizer.isEnabled = true
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
        // Um gesto decidido que o UIKit não deixou começar não prende o próximo toque.
        if mode != .idle && !tracking { mode = .idle; target = nil }
        return true
    }

    func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
        guard let probe, mode == .idle, enabled() else { return false }
        if let press, gestureRecognizer === press {
            let point = press.location(in: probe)
            guard let row = hit(point), !zone(point, row.frame).eye else { return false }
            mode = .lift; target = row.id; origin = point
            return true
        }
        if let pan, gestureRecognizer === pan {
            let moved = pan.translation(in: probe)
            let now = pan.location(in: probe)
            let start = CGPoint(x: now.x - moved.x, y: now.y - moved.y)
            guard let row = hit(start) else { return false }
            let horizontal = fxSwipeIsHorizontal(dx: moved.x, dy: moved.y)
            if zone(start, row.frame).grip && !horizontal { mode = .grip }
            else if horizontal { mode = .swipe }
            else { return false }
            target = row.id; origin = start
            return true
        }
        return false
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
        // Com a rolagem: juntos até um gesto da lista ser decidido; depois, só ele.
        if let scroll, otherGestureRecognizer === scroll.panGestureRecognizer { return mode == .idle }
        return true
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldBeRequiredToFailBy otherGestureRecognizer: UIGestureRecognizer) -> Bool {
        // O pan da rolagem espera a decisão do pan da lista (que falha na hora se não for dela).
        guard let pan, let scroll else { return false }
        return gestureRecognizer === pan && otherGestureRecognizer === scroll.panGestureRecognizer
    }

    @objc private func pressed(_ recognizer: UILongPressGestureRecognizer) {
        switch recognizer.state {
        case .began:
            guard mode == .lift, let id = target else { return }
            stopScrolling()
            onReorder(id, 0, false)
        case .changed:
            guard mode == .lift, let id = target, let probe else { return }
            onReorder(id, recognizer.location(in: probe).y - origin.y, false)
        case .ended, .cancelled, .failed:
            if mode == .lift { finish(deferred: false) }
        default:
            break
        }
    }

    @objc private func panned(_ recognizer: UIPanGestureRecognizer) {
        switch recognizer.state {
        case .began, .changed:
            guard let id = target, let probe else { return }
            let moved = recognizer.translation(in: probe)
            if mode == .swipe {
                onSwipe(id, moved.x, false)
            } else if mode == .grip {
                if recognizer.state == .began { stopScrolling() }
                onReorder(id, moved.y, false)
            }
        case .ended, .cancelled, .failed:
            if mode == .swipe || mode == .grip { finish(deferred: false) }
        default:
            break
        }
    }

    private func finish(deferred: Bool) {
        let ended = mode
        let id = target
        mode = .idle
        target = nil
        guard let id, ended != .idle else { return }
        // Os fechos de AGORA (o `release` os troca logo depois do `detach`).
        let deliver: (UInt32, CGFloat, Bool) -> Void = ended == .swipe ? onSwipe : onReorder
        if deferred {
            DispatchQueue.main.async { deliver(id, 0, true) }
        } else {
            deliver(id, 0, true)
        }
    }
}

/// A sonda da lista: `UIView` vazia atrás do conteúdo, sem toque nem
/// acessibilidade. Ao entrar na janela, prende `FxListGestures` ao UIScrollView.
private final class FxListTouchProbe: UIView {
    var gestures: FxListGestures?
    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = false
        backgroundColor = .clear
        isAccessibilityElement = false
        accessibilityElementsHidden = true
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }
    override func didMoveToWindow() {
        super.didMoveToWindow()
        gestures?.attach(self)
    }
}

/// A ponte: o `FxListGestures` é o coordenador (um por sonda, fora do estado da
/// `EffectsView` — os fechos prendem a view e ela não o prende de volta).
@MainActor
private struct FxListTouchBridge: UIViewRepresentable {
    let enabled: () -> Bool
    let rtl: Bool
    let hit: (CGPoint) -> (id: UInt32, frame: CGRect)?
    let onSwipe: (UInt32, CGFloat, Bool) -> Void
    let onReorder: (UInt32, CGFloat, Bool) -> Void

    func makeCoordinator() -> FxListGestures { FxListGestures() }
    func makeUIView(context: Context) -> FxListTouchProbe {
        let view = FxListTouchProbe()
        configure(context.coordinator, view)
        return view
    }
    func updateUIView(_ view: FxListTouchProbe, context: Context) { configure(context.coordinator, view) }
    static func dismantleUIView(_ view: FxListTouchProbe, coordinator: FxListGestures) {
        view.gestures = nil
        coordinator.release()
    }
    private func configure(_ gestures: FxListGestures, _ view: FxListTouchProbe) {
        gestures.enabled = enabled
        gestures.rtl = rtl
        gestures.hit = hit
        gestures.onSwipe = onSwipe
        gestures.onReorder = onReorder
        view.gestures = gestures
        gestures.attach(view)
    }
}

/// Segurar (0,4 s) e arrastar uma linha da pilha, no UIScrollView dela: o gesto do SwiftUI
/// em cada item prendia a rolagem (a mesma razão de `FxListGestures`).
@MainActor private final class FxStripDrag: NSObject, UIGestureRecognizerDelegate {
    var enabled: () -> Bool = { false }
    var hit: (CGPoint) -> UInt32? = { _ in nil }
    var onMove: (UInt32, CGFloat, Bool) -> Void = { _, _, _ in }
    private weak var probe: UIView?
    private weak var scroll: UIScrollView?
    private var press: UILongPressGestureRecognizer?
    private var target: UInt32?
    private var startY: CGFloat = 0

    func attach(_ view: UIView) {
        probe = view
        guard view.window != nil else { detach(); return }
        var ancestor = view.superview
        while let current = ancestor, !(current is UIScrollView) { ancestor = current.superview }
        guard let found = ancestor as? UIScrollView else { return }
        if found === scroll, press?.view === found { return }
        detach()
        let recognizer = UILongPressGestureRecognizer(target: self, action: #selector(pressed(_:)))
        recognizer.minimumPressDuration = 0.4
        recognizer.delegate = self
        found.addGestureRecognizer(recognizer)
        press = recognizer
        scroll = found
    }

    func detach() {
        if let press { press.view?.removeGestureRecognizer(press) }
        press = nil
        scroll = nil
        guard let id = target else { return }
        target = nil
        let end = onMove
        DispatchQueue.main.async { end(id, 0, true) }
    }

    func release() {
        detach()
        enabled = { false }
        hit = { _ in nil }
        onMove = { _, _, _ in }
    }

    /// Só as linhas dos efeitos: segurar uma régua ou um nome de ajuste não é com este gesto.
    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
        guard let probe, enabled() else { return false }
        return hit(touch.location(in: probe)) != nil
    }

    @objc private func pressed(_ gesture: UILongPressGestureRecognizer) {
        switch gesture.state {
        case .began:
            guard let probe, enabled(), let id = hit(gesture.location(in: probe)) else { return }
            target = id
            startY = gesture.location(in: nil).y
            onMove(id, 0, false)
        case .changed:
            if let id = target { onMove(id, gesture.location(in: nil).y - startY, false) }
        case .ended, .cancelled, .failed:
            guard let id = target else { return }
            target = nil
            onMove(id, gesture.location(in: nil).y - startY, true)
        default: break
        }
    }
}

private final class FxStripProbe: UIView {
    var drag: FxStripDrag?
    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = false
        backgroundColor = .clear
        accessibilityElementsHidden = true
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }
    override func didMoveToWindow() {
        super.didMoveToWindow()
        drag?.attach(self)
    }
}

@MainActor
private struct FxStripDragBridge: UIViewRepresentable {
    let enabled: () -> Bool
    let hit: (CGPoint) -> UInt32?
    let onMove: (UInt32, CGFloat, Bool) -> Void

    func makeCoordinator() -> FxStripDrag { FxStripDrag() }
    func makeUIView(context: Context) -> FxStripProbe {
        let view = FxStripProbe()
        configure(context.coordinator, view)
        return view
    }
    func updateUIView(_ view: FxStripProbe, context: Context) { configure(context.coordinator, view) }
    static func dismantleUIView(_ view: FxStripProbe, coordinator: FxStripDrag) {
        view.drag = nil
        coordinator.release()
    }
    private func configure(_ drag: FxStripDrag, _ view: FxStripProbe) {
        drag.enabled = enabled
        drag.hit = hit
        drag.onMove = onMove
        view.drag = drag
        drag.attach(view)
    }
}

/// Índice de camada (parte baixa do id empacotado) — o que a "Camada de áudio" guarda.
func fxLayerIndex(_ id: Int64) -> Int { Int(truncatingIfNeeded: id & 0xFFFF_FFFF) }

/// 0.3.1 (plugins 3D): a referência que só aceita câmera / nulo / luz
/// (kParamRefCamera/Null/Light, bits 8..10 das flags). Nenhum bit = qualquer
/// camada; o motor recusa o resto do mesmo jeito (Android: acceptsLayer).
func fxAcceptsLayer(_ flags: UInt32, kind: UInt32) -> Bool {
    let accept = (flags >> 8) & 0x7
    if accept == 0 { return true }
    return (accept & 1 != 0 && kind == 8) || (accept & 2 != 0 && kind == 6) || (accept & 4 != 0 && kind == 9)
}

/// O gráfico da resposta do EQ paramétrico: dB (±24) × frequência (20 Hz–20 kHz,
/// log), com a MESMA conta do filtro que toca (`fxEqResponseDb`).
struct FxEqResponseGraph: View {
    let values: [Float]
    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(AureaText.t("afx_eq_response")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            Canvas { context, size in
                let mid = size.height / 2
                let range = 24.0
                for db in [-12.0, 0.0, 12.0] {
                    let y = mid - CGFloat(db / range) * mid
                    var line = Path()
                    line.move(to: CGPoint(x: 0, y: y))
                    line.addLine(to: CGPoint(x: size.width, y: y))
                    context.stroke(line, with: .color(AureaColors.hairline), lineWidth: db == 0 ? 1.5 : 1)
                }
                for hz in [100.0, 1000.0, 10000.0] {
                    let x = CGFloat(log10(hz / 20.0) / 3.0) * size.width
                    var line = Path()
                    line.move(to: CGPoint(x: x, y: 0))
                    line.addLine(to: CGPoint(x: x, y: size.height))
                    context.stroke(line, with: .color(AureaColors.hairline), lineWidth: 1)
                }
                var curve = Path()
                let steps = 160
                for i in 0...steps {
                    let t = Double(i) / Double(steps)
                    let db = min(max(fxEqResponseDb(values, 20.0 * pow(1000.0, t)), -range), range)
                    let point = CGPoint(x: CGFloat(t) * size.width, y: mid - CGFloat(db / range) * mid)
                    if i == 0 { curve.move(to: point) } else { curve.addLine(to: point) }
                }
                context.stroke(curve, with: .color(AureaColors.accent), lineWidth: 2)
            }
            .frame(height: 96)
            .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 8))
            .keepLtr()   // frequência grave → aguda da esquerda para a direita, como todo EQ
        }
        .padding(.leading, 12).padding(.trailing, 4).padding(.vertical, 6)
    }
}

/// O nome de um preset do efeito (o do app antigo: Impacto/Na mão/Glitch do
/// Tremor…), no idioma do app; `fallback` = o nome que o motor publica.
func fxPresetLabel(_ pid: String, _ fallback: String) -> String {
    switch pid {
    case "copies_line", "copies_orbit", "copies_magnet", "copies_field":
        return AureaText.t(pid)
    case "voice_deep", "voice_high", "voice_small", "voice_monster", "voice_robot", "voice_radio":
        return AureaText.t("fxp_" + pid)
    case "impact": return AureaText.t("fxp_impact")
    case "handheld": return AureaText.t("fxp_handheld")
    case "glitch": return AureaText.t("fxp_glitch")
    case "saber_default", "saber_lightsaber", "saber_neon", "saber_electric", "saber_fire",
         "saber_plasma", "saber_energy", "saber_soft", "saber_magic":
        return AureaText.t("fxp_" + pid)
    case "classic", "dust", "living_grid": return AureaText.t("fxp_constellation_" + pid)
    case "sphere": return AureaText.t("fx030c_src_sphere")
    case "auto", "social", "restore", "anime", "upscaled", "film": return AureaText.t("fxp_enhance_" + pid)
    default: return sceneToolPresetKey(pid).map { AureaText.t($0) } ?? fallback
    }
}

/// Os ids das máscaras no pacote do motor (`maskData`: 6 da afim, a contagem e,
/// por máscara, 12 de cabeçalho com o id no 1º e o nº de pontos no 8º, + 6 por ponto).
func fxMaskIds(_ raw: [NSNumber]) -> [UInt32] {
    let data = raw.map(\.floatValue)
    guard data.count >= 7 else { return [] }
    var ids: [UInt32] = [], offset = 7
    for _ in 0..<max(0, Int(data[6])) {
        guard offset + 12 <= data.count else { break }
        let points = Int(data[offset + 7]) * 6
        ids.append(UInt32(max(0, data[offset])))
        offset += 12 + max(0, points)
    }
    return ids
}


@MainActor
struct ColorCurveEditor: View {
    let layer: Int64
    let effect: UInt32
    let param: UInt32
    /// Nomes dos 4 canais (curvas de matiz da Correção de cor, 0.3.0); nil = RGB/R/G/B.
    var channelNames: [String]? = nil
    @EnvironmentObject private var model: AureaModel
    @State private var channel: UInt32 = 0
    @State private var selected = 0
    @State private var points: [Float] = []
    @State private var samples: [Float] = []
    @State private var gesturing = false
    private var labels: [String] { channelNames ?? ["RGB", AureaText.t("curve_color_red"), AureaText.t("curve_color_green"), AureaText.t("curve_color_blue")] }
    private var tint: Color {
        channelNames != nil ? AureaColors.text
            : [AureaColors.text, Color(red: 1, green: 0.45, blue: 0.45), Color(red: 0.41, green: 0.84, blue: 0.61), Color(red: 0.45, green: 0.72, blue: 1)][Int(channel)]
    }
    private func reload() {
        points = model.engine.effectCurve(layer, effect: effect, param: param, channel: channel, samples: false).map { $0.floatValue }
        samples = model.engine.effectCurve(layer, effect: effect, param: param, channel: channel, samples: true).map { $0.floatValue }
        selected = min(max(0, selected), max(0, points.count / 2 - 1))
    }
    private func begin() { if !gesturing { gesturing = true; model.beginGesture("curva de cor") } }
    private func finish() { if gesturing { gesturing = false; model.endGesture(); reload() } }
    private func edit(_ action: UInt32, x: Float = 0, y: Float = 0) {
        let result = model.engine.editEffectCurve(layer, effect: effect, param: param, channel: channel, action: action, point: UInt32(selected), x: x, y: y)
        if result >= 0 { selected = Int(result) }; reload()
    }
    private func axis(_ index: Int) -> some View {
        let label = AureaText.t(index == 0 ? "curve_color_input" : "curve_color_output")
        return VStack(alignment: .leading, spacing: 0) {
            Text(label + " \(Int((points[selected * 2 + index] * 255).rounded()))").font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
            Slider(value: Binding(get: { Double(points[selected * 2 + index]) }, set: { value in
                begin(); edit(0, x: index == 0 ? Float(value) : points[selected * 2], y: index == 1 ? Float(value) : points[selected * 2 + 1])
            }), in: 0...1, onEditingChanged: { active in if active { begin() } else { finish() } })
                .disabled(index == 0 && (selected == 0 || selected + 1 == points.count / 2))
                .accessibilityLabel(label).accessibilityIdentifier("fx.curve.axis.\(index)")
        }
    }
    private var graph: some View {
        GeometryReader { geo in
            let pad: CGFloat = 18
            let w = max(1, geo.size.width - 2 * pad); let h = max(1, geo.size.height - 2 * pad)
            let at: (Float, Float) -> CGPoint = { x, y in CGPoint(x: pad + CGFloat(x) * w, y: pad + CGFloat(1 - y) * h) }
            Canvas { context, _ in
                var grid = Path()
                for i in 0...4 { let v = Float(i) / 4; grid.move(to: at(v, 0)); grid.addLine(to: at(v, 1)); grid.move(to: at(0, v)); grid.addLine(to: at(1, v)) }
                context.stroke(grid, with: .color(AureaColors.muted.opacity(0.18)), lineWidth: 1)
                var diagonal = Path(); diagonal.move(to: at(0, 0)); diagonal.addLine(to: at(1, 1))
                context.stroke(diagonal, with: .color(AureaColors.muted.opacity(0.35)), lineWidth: 1)
                var path = Path()
                for i in samples.indices { let p = at(Float(i) / Float(max(1, samples.count - 1)), samples[i]); if i == 0 { path.move(to: p) } else { path.addLine(to: p) } }
                context.stroke(path, with: .color(tint), lineWidth: 2)
                for i in 0..<points.count / 2 {
                    let p = at(points[i * 2], points[i * 2 + 1]); let r: CGFloat = i == selected ? 7 : 5
                    context.fill(Path(ellipseIn: CGRect(x: p.x - r, y: p.y - r, width: r * 2, height: r * 2)), with: .color(i == selected ? AureaColors.accent : tint))
                    context.fill(Path(ellipseIn: CGRect(x: p.x - 2, y: p.y - 2, width: 4, height: 4)), with: .color(AureaColors.chip))
                }
            }.background(AureaColors.chip).contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0).onChanged { value in
                    let x = Float((value.location.x - pad) / w); let y = Float(1 - (value.location.y - pad) / h)
                    if !gesturing {
                        begin()
                        let hit = (0..<points.count / 2).min { a, b in
                            let pa = at(points[a * 2], points[a * 2 + 1]); let pb = at(points[b * 2], points[b * 2 + 1])
                            return hypot(pa.x - value.location.x, pa.y - value.location.y) < hypot(pb.x - value.location.x, pb.y - value.location.y)
                        }
                        if let hit, hypot(at(points[hit * 2], points[hit * 2 + 1]).x - value.location.x, at(points[hit * 2], points[hit * 2 + 1]).y - value.location.y) <= 24 { selected = hit }
                        else { edit(1, x: x, y: y) }
                    } else { edit(0, x: x, y: y) }
                }.onEnded { _ in finish() })
                .accessibilityLabel(AureaText.t("curve_color_graph")).accessibilityHint(AureaText.t("curve_color_hint"))
                .accessibilityIdentifier("fx.curve.graph")
        }.frame(height: 190)
    }
    var body: some View {
        VStack(spacing: 8) {
            HStack(spacing: 4) {
                ForEach(0..<4, id: \.self) { i in
                    Button { finish(); channel = UInt32(i); selected = 0; reload() } label: {
                        Text(channelNames?[i] ?? ["RGB", "R", "G", "B"][i]).font(.aurea(size: channelNames == nil ? 13 : 10))
                            .lineLimit(2).multilineTextAlignment(.center).frame(maxWidth: .infinity, minHeight: 44)
                            .background(channel == UInt32(i) ? AureaColors.accent.opacity(0.18) : AureaColors.chip).clipShape(RoundedRectangle(cornerRadius: 8))
                    }.buttonStyle(.plain).foregroundStyle(channel == UInt32(i) ? AureaColors.accent : AureaColors.text)
                        .accessibilityLabel(labels[i]).accessibilityAddTraits(channel == UInt32(i) ? .isSelected : [])
                        .accessibilityIdentifier("fx.curve.channel.\(i)")
                }
            }
            graph
            Text(AureaText.t("curve_color_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).frame(maxWidth: .infinity, alignment: .leading)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 4) {
                    ForEach(0..<points.count / 2, id: \.self) { i in
                        Button { finish(); selected = i } label: {
                            Text("\(i + 1)").font(.aurea(size: 13)).frame(minWidth: 44, minHeight: 44)
                                .background(selected == i ? AureaColors.accent.opacity(0.18) : AureaColors.chip).clipShape(RoundedRectangle(cornerRadius: 8))
                        }.buttonStyle(.plain).foregroundStyle(AureaColors.text)
                            .accessibilityLabel(AureaText.t("curve_color_point") + " \(i + 1)")
                            .accessibilityAddTraits(selected == i ? .isSelected : []).accessibilityIdentifier("fx.curve.point.\(i)")
                    }
                }
            }
            if points.count >= 4 { axis(0); axis(1) }
            HStack {
                Button(AureaText.t("panel_redefinir")) { finish(); edit(3); model.refreshModel(force: true) }.frame(minHeight: 44).accessibilityIdentifier("fx.curve.reset")
                Spacer()
                Button(AureaText.t("common_delete")) { finish(); edit(2); model.refreshModel(force: true) }.frame(minHeight: 44)
                    .disabled(selected == 0 || selected + 1 >= points.count / 2).accessibilityIdentifier("fx.curve.delete")
            }.font(.aurea(size: 13)).tint(AureaColors.accent)
        }.onAppear { reload() }.onChange(of: model.status.modelRevision) { _ in if !gesturing { reload() } }.onDisappear { finish() }
    }
}

/// Cabeçalho de SEÇÃO da referência (`effect_setting_static_section`, 43): faixa
/// `fxLowSurface` de 40 colada embaixo (3 de folga em cima), seta de 20 no texto a
/// 30 % que gira 0→90° em 300 ms acelera-desacelera, título 14 regular (margem 13)
/// e o interruptor opcional (margem 20). A contagem "N ajustes" quando recolhida é
/// extra do AUREA. Tocar na faixa abre/recolhe; o interruptor escreve o Bool.
/// Ids `effects.section.<efeito>.<ordinal>` / `effects.section.toggle.<efeito>.<ordinal>`
/// (o "Avançado" usa `effects.section.<efeito>.advanced`), iguais no Android.
struct FxSectionHeader: View {
    let title: String
    let open: Bool
    let count: Int
    let identifier: String
    var toggleIdentifier: String? = nil
    var toggleLabel = ""
    /// nil = sem interruptor.
    var toggleOn: Bool? = nil
    var toggleEnabled = true
    let onOpen: (Bool) -> Void
    var onToggle: (Bool) -> Void = { _ in }
    @Environment(\.layoutDirection) private var layoutDirection

    var body: some View {
        let countText = count == 1 ? AureaText.t("ds_1_ajuste") : AureaText.t("ds_adjustment_count", count)
        let angle: Double = open ? (layoutDirection == .rightToLeft ? -90 : 90) : 0
        return VStack(spacing: 0) {
            Spacer().frame(height: FxParamMath.ROW_SECTION - 40)
            HStack(spacing: 0) {
                HStack(spacing: 0) {
                    CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 20, color: AureaColors.text.opacity(0.3))
                        .mirrorsInRtl()
                        .rotationEffect(.degrees(angle))
                        .animation(.timingCurve(0.42, 0, 0.58, 1, duration: Double(FxParamMath.SECTION_ARROW_MS) / 1000), value: open)
                    Text(title).font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                        .lineLimit(1).truncationMode(.tail)
                        .padding(.leading, 13)
                    if !open {
                        Text(countText).font(.aurea(size: 12)).foregroundStyle(AureaColors.fxTipText).lineLimit(1)
                            .padding(.leading, 8)
                    }
                    Spacer(minLength: 0)
                }
                .padding(.leading, 6).padding(.trailing, 10)
                .frame(maxWidth: .infinity).frame(height: 40)
                .contentShape(Rectangle())
                .onTapGesture { onOpen(!open) }
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(AureaText.t(open ? "fxui_a11y_section_collapse" : "fxui_a11y_section_expand", title))
                .accessibilityValue(open ? "" : countText)
                .accessibilityAddTraits(.isButton)
                .accessibilityAction { onOpen(!open) }
                .accessibilityIdentifier(identifier)
                if let toggleOn {
                    AureaToggle(checked: toggleOn, enabled: toggleEnabled) { onToggle($0) }
                        .accessibilityLabel(toggleLabel)
                        .accessibilityValue(AureaText.t(toggleOn ? "common_on" : "common_off"))
                        .modifier(OptionalIdentifier(tag: toggleIdentifier))
                    Spacer().frame(width: 20)
                }
            }
            .frame(height: 40)
            .background(AureaColors.fxLowSurface)
        }
        .frame(height: FxParamMath.ROW_SECTION)
    }
}

/// DICA só de leitura: ⓘ 14 + texto 12 em `fxTipText`, margens 8, acima da linha.
/// Id `effects.tip.<efeito>.<índice>`.
struct FxTipRow: View {
    let effectId: UInt32
    let index: UInt32
    let text: String

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            CupertinoGlyph.text(CupertinoGlyph.InfoCircle, size: 14, color: AureaColors.fxTipText).padding(.top, 1)
            Text(text).font(.aurea(size: 12)).foregroundStyle(AureaColors.fxTipText)
                .fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 8).padding(.top, 6).padding(.bottom, 2)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("fxui_a11y_tip", text))
        .accessibilityIdentifier("effects.tip.\(effectId).\(index)")
    }
}


// =============================================================================
// Omega grid (0.3.5): "Controlado por" no painel da grade
//
// No topo dos controles do efeito da grade (a camada controladora): a caixa
// suspensa da interface nova (AureaDropdown) com Nenhum, os nulos da composição
// e "Criar nulo de controle". Vincular faz a grade inteira seguir o nulo
// (posição, rotação X/Y/Z, escala, âncora) e a cadeia de pais dele, sem teto;
// a regra e a recusa do ciclo são do motor (Engine::set_grid_control_null).
// Par do Android: GridControlRow.kt + state/GridControl.kt. Ids `grid.control`,
// `grid.control.none`, `grid.control.null.<id>`, `grid.control.create`.
// =============================================================================

/// Respostas de `setGridControlNull` (= `grid::kLink*` do motor; `GridLink` do Kotlin).
enum GridLink {
    static let ok: Int32 = 0
    static let notGrid: Int32 = 1
    static let notNull: Int32 = 2
    static let cycle: Int32 = 3
    static let locked: Int32 = 4
    static let failed: Int32 = 5
}

/// Uma camada como o seletor precisa (`GridNode` do Kotlin).
struct GridNode: Equatable {
    let id: Int64
    let kind: UInt32
    let name: String
    let parentIndex: Int32
}

/// O pai vigente (0 = Nenhum) e os nulos que podem controlar a grade
/// (`gridControlChoices` do Kotlin): os nulos menos a própria grade. Os que
/// seguem a grade continuam na lista; o motor recusa o ciclo e a UI explica.
struct GridControlChoices: Equatable {
    let current: Int64
    let currentName: String?
    let nulls: [GridNode]

    static let nullKind: UInt32 = 6

    init(nodes: [GridNode], grid: Int64) {
        let parent = nodes.firstIndex { $0.id == grid }.flatMap { index -> GridNode? in
            let p = Int(nodes[index].parentIndex)
            return p >= 0 && p < nodes.count ? nodes[p] : nil
        }
        current = parent?.id ?? 0
        currentName = parent?.name
        nulls = nodes.filter { $0.kind == GridControlChoices.nullKind && $0.id != grid }
    }
}

@MainActor struct GridControlRow: View {
    @EnvironmentObject private var model: AureaModel

    var body: some View {
        if let grid = model.primarySelection {
            let choices = GridControlChoices(
                nodes: model.layers.map { GridNode(id: $0.id, kind: $0.kind, name: $0.name, parentIndex: $0.parentIndex) },
                grid: grid)
            let locked = model.layers.first { $0.id == grid }?.locked ?? false
            let none = AureaText.t("om_grid_controlled_none")
            let header = AureaText.t("om_grid_nulls_header")
            VStack(spacing: 0) {
                HStack(spacing: 0) {
                    Text(AureaText.t("om_grid_controlled_by"))
                        .font(.aurea(size: 14)).foregroundStyle(AureaColors.text).lineLimit(1)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 8)
                    AureaDropdown(value: choices.currentName.map { $0.isEmpty ? header : $0 } ?? none,
                                  width: nil, tone: .editor, enabled: !locked, tag: "grid.control",
                                  accessibilityLabel: AureaText.t("om_grid_controlled_by")) {
                        entries(grid: grid, choices: choices, none: none, header: header)
                    }
                    .frame(maxWidth: .infinity)
                    .layoutPriority(1)
                }
                .frame(minHeight: 48)
                FxBodyNotice(text: AureaText.t("om_grid_controlled_hint"))
            }
            .padding(.horizontal, 2).padding(.vertical, 2)
        }
    }

    private func entries(grid: Int64, choices: GridControlChoices, none: String, header: String) -> [MenuEntry] {
        var list: [MenuEntry] = [
            .item(none, selected: choices.current == 0, tag: "grid.control.none") {
                if choices.current != 0 { model.setGridControlNull(grid, nullId: 0) }
            },
        ]
        if !choices.nulls.isEmpty {
            list.append(.divider)
            list.append(.header(header))
            for node in choices.nulls {
                list.append(.item(node.name.isEmpty ? header : node.name, glyph: CupertinoGlyph.SmallcircleCircle,
                                  selected: node.id == choices.current, tag: "grid.control.null.\(node.id)") {
                    if node.id != choices.current { model.setGridControlNull(grid, nullId: node.id) }
                })
            }
        }
        list.append(.divider)
        list.append(.item(AureaText.t("om_grid_create_control_null"), glyph: CupertinoGlyph.Plus, tag: "grid.control.create") {
            model.createGridControlNull(grid)
        })
        return list
    }
}

// =============================================================================
//  Aurea / platform / ios / app / ContentView.swift
//
//  A raiz: Home ou Editor, mais o aviso flutuante (o "toast" que o Android usa
//  para dizer o que aconteceu sem interromper). Nada de navegação de sistema
//  entre as duas: o editor é uma TELA, não uma pilha — voltar salva o projeto e
//  volta para a Home, como no Android.
// =============================================================================
import SwiftUI

struct ContentView: View {
    @EnvironmentObject private var model: AureaModel
    /// 0.3.2: config remota assinada (AppConfig.swift): abaixo da versão mínima, só a tela de atualizar.
    @ObservedObject private var appConfig = AppConfigStore.shared
    /// UI v2 (teste): com o painel de baixo à vista, o teclado mora nele (EditorView).
    @ObservedObject private var uiV2 = UiV2.shared
    @ObservedObject private var keypadHost = UiV2KeypadHost.shared
    /// 0.4.1: conta obrigatória de novo — sem sessão, o app inteiro é a tela de conta.
    @EnvironmentObject private var conta: ContaModel
    @State private var pageWidth = UIScreen.main.bounds.width

    var body: some View {
        ZStack {
            AureaColors.background.ignoresSafeArea()

            if appConfig.updateRequired, let forced = appConfig.config {
                ForcedUpdateView(config: forced).zIndex(10)
            } else if !conta.logado && !skipEntryScreensForTesting {
                // 0.4.1: sem sessão guardada, só a tela de conta (como até a 0.1.4).
                ContaView().zIndex(5)
            } else {
            switch model.screen {
            case .home:
                HomeView()
                    .transition(.offset(x: -pageWidth / 3)).zIndex(0)
            case .hyper:
                HyperView()
                    .transition(.offset(x: pageWidth)).zIndex(1)
            case .editor:
                EditorView()
                    // Saiu do editor por qualquer caminho: a reprodução e o
                    // som param junto (o áudio seguia tocando na Home).
                    .onDisappear { model.stopPlayback() }
                    // Entra pela borda de "frente" da leitura: `.trailing` é a
                    // direita no LTR e a esquerda em árabe, sem depender de o
                    // `offset(x:)` ser espelhado ou não pelo RTL.
                    .transition(.move(edge: .trailing)).zIndex(1)
            }
            }

            // AureaMCP: conexão com os agentes de IA e as confirmações que eles pedem (Home e editor).
            AureaMcpRoot()

            if model.importingMedia || model.openingProject {
                ZStack {
                    Color(hex: 0x17191D).opacity(221.0 / 255.0).ignoresSafeArea().contentShape(Rectangle()).onTapGesture {}
                    VStack(spacing: 12) {
                        AureaActivityIndicator()
                        Text(model.openingProject ? AureaText.t("export_service_preparing") : model.operationMessage)
                            .font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
                    }
                }
                .zIndex(2)
            }

            // O motor não subiu: a UI DIZ (nunca uma tela que parece pronta e
            // não desenha nada). Sem GPU o editor continua abrindo — timeline,
            // comandos e export — e é isso que a mensagem explica.
            if !model.started, let failure = model.startError {
                VStack {
                    Spacer()
                    Text(failure)
                        .font(AureaType.tiny)
                        .foregroundStyle(AureaColors.warning)
                        .multilineTextAlignment(.center)
                        .padding(.horizontal, 16)
                        .padding(.vertical, 10)
                        .background(AureaColors.surface.opacity(0.96), in: RoundedRectangle(cornerRadius: 10))
                        .overlay(RoundedRectangle(cornerRadius: 10).stroke(AureaColors.warning.opacity(0.4), lineWidth: 1))
                        .padding(.horizontal, 24)
                        .padding(.bottom, 120)
                }
            }

            if let toast = model.toast {
                VStack {
                    Spacer()
                    if let action = model.toastAction {
                        // Aviso com ação ("Efeito apagado · Desfazer"): o botão é um toque só.
                        HStack(spacing: 12) {
                            Text(toast).font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
                            Button(action.label) { model.runToastAction() }
                                .font(.aurea(size: 13, weight: .semibold))
                                .foregroundStyle(AureaColors.accent)
                                .frame(minHeight: 44)
                                .accessibilityIdentifier("toast.action")
                        }
                        .padding(.horizontal, 16)
                        .padding(.vertical, 2)
                        .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 12))
                        .padding(.horizontal, 24)
                        .padding(.bottom, 96)
                    } else {
                        Text(toast)
                            .font(.aurea(size: 13))
                            .foregroundStyle(AureaColors.text)
                            .padding(.horizontal, 16)
                            .padding(.vertical, 10)
                            .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 12))
                            .padding(.horizontal, 24)
                            .padding(.bottom, 96)
                            .allowsHitTesting(false)
                    }
                }
                .transition(.opacity)
                .allowsHitTesting(!model.importingMedia && !model.openingProject)
                .zIndex(3)
            }
        }
        .overlay {
            if let request = model.liveNoticePopup { LiveNoticePopup(request: request) }
            if model.showProjectSettings {
                // 0.4.5: o conta-gotas da cor de fundo recolhe a tela cheia; o painel sai da
                // frente da prévia até a cor voltar (fica montado: o passo de desfazer continua).
                ProjectSettingsPanel(onDismiss: { model.showProjectSettings = false })
                    .opacity(model.eyedropper?.collapsed == true ? 0 : 1)
                    .allowsHitTesting(model.eyedropper?.collapsed != true)
                    .accessibilityHidden(model.eyedropper?.collapsed == true)
            }
            if let request = model.actionSheet { AureaActionSheet(title: request.title, message: request.message, actions: request.actions) { model.actionSheet = nil } }
            if let request = model.colorSheet {
                // Omega aparência (P0-5 / P1-8): com âncora, o balão com o seletor
                // embutido; sem âncora, o seletor em tela cheia (ColorPickerKit.swift).
                // Fechar = `onDone` do pedido, uma vez (o `ColorPickerSheet` antigo fica de reserva).
                let close: () -> Void = {
                    guard model.colorSheet?.id == request.id else { return }
                    model.colorSheet = nil; request.onDone()
                }
                Group {
                    if request.anchor != nil {
                        ColorPopover(request: request, onDismiss: close)
                    } else {
                        ColorPickerFull(request: request, onDismiss: close)
                    }
                }.id(request.id)
            }
            if let request = model.text3DFontSheet { T3DFontSheet(request: request) { model.text3DFontSheet = nil }.id(request.id) }
            if let request = model.numericKeypad, !(uiV2.animV2 && keypadHost.inlineVisible) { NumericKeypadSheet(request: request) {
                guard model.numericKeypad?.id == request.id else { return }
                model.numericKeypad = nil
            }.id(request.id) }
            if let request = model.namePrompt { AureaNamePrompt(title: request.title, initial: request.initial, onConfirm: request.onConfirm, onDismiss: { model.namePrompt = nil }).id(request.id) }
            if let request = model.presetDialog { PresetDialog(request: request) { model.presetDialog = nil }.id(request.id) }
            // 1.1.5 "Desfazer pré-composição": o grupo tem efeitos — levar para uma camada de ajuste?
            if let groups = model.ungroupEffectsConfirm {
                AureaAlert(title: AureaText.t("ungroup_fx_title"), message: AureaText.t("ungroup_fx_message"),
                           confirmLabel: AureaText.t("ungroup_fx_confirm"),
                           onConfirm: {
                               model.ungroupEffectsConfirm = nil
                               model.ungroup(groups: groups, effectsToAdjustment: true)
                           },
                           onDismiss: { model.ungroupEffectsConfirm = nil })
            }
            // F11: "Agrupar em uma pasta?" depois de importar variantes da mesma família.
            FontGroupOfferHost()
            // 1.1.5: presets por QR — o QR de um preset, o leitor e o link aurea://preset/<id>.
            PresetQrHost()
        }
        .sheet(item: $model.expressionSheet) { request in
            ExpressionSheet(request: request) {
                guard model.expressionSheet?.id == request.id else { return }
                model.expressionSheet = nil
            }
            .presentationDetents([.large])
        }
        .background {
            GeometryReader { geometry in
                Color.clear.onAppear { pageWidth = geometry.size.width }
                    .onChange(of: geometry.size.width) { pageWidth = $0 }
            }
        }
        .animation(.timingCurve(0.4, 0, 0.2, 1, duration: 0.5), value: model.screen)
        .overlay(alignment: .bottom) { PerformanceTestBadge().padding(.bottom, 6) }
        .onChange(of: model.toast) { value in
            guard value != nil else { model.toastAction = nil; return }
            // O aviso passivo some sozinho, como o do Android.
            // Com ação ("Desfazer"), 4 s para dar tempo do toque.
            DispatchQueue.main.asyncAfter(deadline: .now() + (model.toastAction != nil ? 4.0 : 3.2)) {
                if model.toast == value { model.toast = nil; model.toastAction = nil }
            }
        }
    }
}

/// ChromeKit.kt's twelve spoke indicator, one discrete revolution per second.
struct AureaActivityIndicator: View {
    var size: CGFloat = 22
    var body: some View {
        SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / 12.0)) { timeline in
            Canvas { context, bounds in
                let step = Int(timeline.date.timeIntervalSinceReferenceDate * 12) % 12
                let radius = min(bounds.width, bounds.height) / 2, width = radius * 0.18
                for index in 0..<12 {
                    let angle = Double((index + step) * 30 - 90) * .pi / 180
                    let x = CGFloat(cos(angle)), y = CGFloat(sin(angle))
                    var line = Path()
                    line.move(to: CGPoint(x: bounds.width / 2 + x * radius * 0.5, y: bounds.height / 2 + y * radius * 0.5))
                    line.addLine(to: CGPoint(x: bounds.width / 2 + x * (radius - width / 2), y: bounds.height / 2 + y * (radius - width / 2)))
                    context.stroke(line, with: .color(AureaColors.text.opacity(0.25 + 0.75 * Double(index) / 11)), style: StrokeStyle(lineWidth: width, lineCap: .round))
                }
            }.frame(width: size, height: size)
        }
    }
}

#Preview {
    { let m = AureaModel(); return ContentView().environmentObject(m).environmentObject(ContaModel()).environmentObject(m.playheadClock) }()
}

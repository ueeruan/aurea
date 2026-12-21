// =============================================================================
//  Aurea / platform / ios / app / AureaApp.swift
//
//  O ponto de entrada. É o equivalente do `MainActivity.kt`: uma sessão
//  (@StateObject) para o app inteiro, o motor subindo quando a janela aparece e
//  indo para trás quando ela sai — o mesmo ciclo de vida do Android
//  (`onEnterForeground` / `onEnterBackground` no Activity).
// =============================================================================
import SwiftUI

@main
struct AureaApp: App {
    @StateObject private var model = AureaModel()
    /// A conta opcional, compartilhada com a Home.
    @StateObject private var conta = ContaModel()
    @Environment(\.scenePhase) private var scenePhase
    /// AureaMCP fora do app (18/11/2026): token APNs e as respostas às notificações do agente.
    @UIApplicationDelegateAdaptor(AureaAppDelegate.self) private var appDelegate

    init() {
        // Antes de qualquer tela: a pilha de um crash precisa ser gravada mesmo
        // que ele aconteça no primeiro quadro (CrashReporter.swift).
        CrashReporter.shared.instalar()
        // 1.2.5: a fonte da interface (Personalizar o app) antes da primeira tela.
        AppAppearanceStore.bootstrap()
        // 1.0.8 ("desci até o fim e não consigo apertar nada"): o quique no fim de
        // uma rolagem conta como rolagem em curso e o toque seguinte só a parava;
        // subir "pesado" era o quique voltando. Sem quique nas listas do app
        // (a Comunidade religa para o puxar-para-atualizar: `ScrollBounceProbe`).
        UIScrollView.appearance().bounces = false
    }

    var body: some Scene {
        WindowGroup {
            Group {
                // Debug no SIMULADOR (0.4.6, par do MainActivity): os testes abrem
                // direto, sem as telas de idioma, do criador e da conta.
                if skipEntryScreensForTesting { ContentView() }
                else { LanguageWelcome { CreatorWelcome { ContentView() } } }
            }
                // F13: `themeIdentity` = tema + revisão (um tema próprio editado também redesenha).
                .id(model.themeIdentity)
                .environmentObject(model)
                .environmentObject(conta)
                .environmentObject(model.playheadClock)
                // Idioma do APP (não o do sistema): RTL em árabe e o locale com
                // algarismos ocidentais (DesignSystem.swift, `uiLocale`). `model`
                // é @StateObject e `language` é @Published: trocar nos Ajustes
                // refaz este body e o ambiente desce na hora — folhas e capas
                // apresentadas abaixo herdam. O que é dado no eixo X fica LTR
                // por `keepLtr()` (timeline, palco, transporte, curvas).
                .environment(\.layoutDirection, model.language.layoutDirection)
                .environment(\.locale, model.language.uiLocale)
                // 0.3.3 tema: o app inteiro (Home e editor) é escuro na paleta
                // AUREA: barra de status e controles do sistema no modo escuro.
                .preferredColorScheme(.dark)
                .onAppear {
                    // 1.1.1: Mostrar toques (Ajustes › Geral), nas janelas do app.
                    TouchIndicator.shared.start()
                    // 1.0.6: os relatórios pendentes saem ANTES de ligar o motor — um crash
                    // que se repete em toda abertura não pode impedir o envio do anterior.
                    // Relatórios de crash só saem com conta: o cadastro avisa do envio antes.
                    if conta.logado { CrashReporter.shared.enviarPendentes(sessao: conta.sessao()) }
                    model.start()
                    // 0.3.2: config remota assinada (atualização obrigatória, política do AureaHyper, aviso).
                    AppConfigStore.shared.refresh(force: true)
                    // Assinaturas (16/11/2026): renovações e compras de fora do app chegam por Transaction.updates.
                    AureaSubscriptions.shared.startListening()
                    // Número de cadastrados + revalidação (com rede; offline, segue dentro).
                    conta.aoAbrir()
#if DEBUG
                    model.prepareParityCapture()
#endif
                }
                .onChange(of: conta.logado) { dentro in
                    CrashReporter.shared.enviarPendentes(sessao: dentro ? conta.sessao() : nil)
                }
                // Bugs 0.3.4 (importar projeto): um arquivo do projeto aberto de
                // fora (Arquivos, AirDrop, mensageiro, "Abrir com") entra como
                // projeto NOVO — o mesmo caminho de "Importar arquivo do projeto".
                // Antes o app não declarava os tipos e nada chegava aqui.
                .onOpenURL { url in
                    // 0.4.1: a volta da folha do Google (GoogleLogin.swift) não é projeto.
                    if GoogleLogin.tratar(url) { return }
                    // AureaMCP: aurea://mcp/pair?code=… (página de autorização do agente) abre o AureaMCP com o código.
                    if AureaMcpClient.shared.openPairLink(url) { return }
                    // 1.1.5: aurea://preset/<id> — preset compartilhado por QR (baixa e pergunta antes de adicionar).
                    if PresetQrCenter.shared.openLink(url) { return }
                    openProjectFileFromOutside(url)
                }
        }
        .onChange(of: scenePhase) { phase in
            // O motor tem uma thread de render e decoders de hardware: em
            // segundo plano ele PAUSA e devolve os decoders ao sistema. O
            // projeto fica intacto (é o `Engine::suspend`).
            switch phase {
            case .active:
                model.enterForeground()
                // "Na frente": se o app morrer sem ir ao segundo plano, a próxima abertura sabe.
                CrashReporter.shared.primeiroPlano(true, etapa: "screen=\(model.screen)")
                conta.revalidarSeVencido()
                // No máximo a cada 30 min; o prazo do Hyper "free" é recalculado.
                AppConfigStore.shared.refresh()
                HyperEntitlements.shared.recheck()
            case .background:
                model.enterBackground()
                CrashReporter.shared.primeiroPlano(false, etapa: "")
            case .inactive:
                model.enterInactive()
                // 1.2.2: no alternador de apps o estado é este; arrastar para fora
                // mata o app sem passar pelo segundo plano. Isso é a pessoa
                // fechando, não uma queda (a exportação regrava a marca por quadro).
                CrashReporter.shared.primeiroPlano(false, etapa: "")
            @unknown default: break
            }
        }
    }

    /// Bugs 0.3.4 (importar projeto): o arquivo recebido de outro app.
    private func openProjectFileFromOutside(_ url: URL) {
        guard url.isFileURL else { return }
        let documents = AureaPaths.documents.standardizedFileURL
        let file = url.standardizedFileURL
        // Um `.aurea` da própria pasta do AUREA (tocado no app Arquivos) já
        // está na lista de projetos: importar faria uma cópia.
        if file.pathExtension.lowercased() == "aurea" && file.deletingLastPathComponent().path == documents.path { return }
        // O que o sistema copiou para Documents/Inbox sai depois de importado.
        let inbox = file.path.hasPrefix(documents.appendingPathComponent("Inbox", isDirectory: true).path + "/")
        let model = self.model
        // 1.0.8 (par do EditorStore.openExternalFile): projeto do After Effects
        // (.aep/.aet, .rar, .zip com .aep) vai para a importação do AE; o
        // conteúdo decide, não só o nome.
        if AureaModel.isAeProjectSource(url) {
            model.importHomeAeProject(url, fromOutside: true) {
                if inbox { try? FileManager.default.removeItem(at: url) }
            }
            return
        }
        model.importProjectFile(url) {
            model.refreshProjectList()
            if inbox { try? FileManager.default.removeItem(at: url) }
        }
    }
}

private struct LanguageWelcome<Content: View>: View {
    @AppStorage("aurea.languageChosen") private var chosen = false
    @EnvironmentObject private var model: AureaModel
    @ViewBuilder var content: () -> Content
    private var testing: Bool {
#if DEBUG
        return ProcessInfo.processInfo.environment["AUREA_PARITY_SCENE"] != nil
#else
        return false
#endif
    }
    var body: some View {
        if chosen || testing { content() }
        else {
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    Text("AUREA").font(.title).bold()
                    Text("Choose your language · Escolha seu idioma").font(.title2)
                    ForEach(AureaLanguage.allCases) { language in
                        Button {
                            model.language = language
                            chosen = true
                        } label: {
                            Text(language.label).frame(maxWidth: .infinity, minHeight: 48)
                        }.buttonStyle(.bordered).accessibilityIdentifier("welcome.language.\(language.rawValue)")
                    }
                }.padding(24)
            }.background(AureaColors.background)
        }
    }
}

/// O bonequinho do Aurea em pixel art mandando um coração. Desenho próprio em
/// grade — a MESMA grade e as mesmas cores do Android (home/PrivacyMascot.kt).
private struct PrivacyMascot: View {
    static let figure = [
        "...KKKKKK...",
        ".KKYYYYYYKK.",
        ".KYYYYYYYYK.",
        "KYYYYYYYYYYK",
        "KYYKYYYYKYYK",
        "KYYKYYYYKYYK",
        "KYPYYYYYYPYK",
        "KYYYKYYKYYYK",
        "KYYYYKKYYYYK",
        ".KYYYYYYYYK.",
        ".KKYYYYYYKK.",
        "...KKKKKK...",
    ]
    static let heart = [".RR.RR.", "RLRRRRR", "RRRRRRR", ".RRRRR.", "..RRR..", "...R..."]

    static func color(_ c: Character) -> Color? {
        switch c {
        case "K": return Color(red: 0x3B / 255, green: 0x2A / 255, blue: 0x1A / 255)
        case "Y": return Color(red: 0xF5 / 255, green: 0xC5 / 255, blue: 0x42 / 255)
        case "P": return Color(red: 1, green: 0x8F / 255, blue: 0xA3 / 255)
        case "R": return Color(red: 1, green: 0x3B / 255, blue: 0x5C / 255)
        case "L": return Color(red: 1, green: 0xD1 / 255, blue: 0xDC / 255)
        default: return nil
        }
    }

    var body: some View {
        // SwiftUI.: o app tem a própria TimelineView (a timeline do editor).
        SwiftUI.TimelineView(.animation) { timeline in
            let t = timeline.date.timeIntervalSinceReferenceDate
            Canvas { context, size in
                let px = size.height / 16
                let top = size.height - 12 * px
                Self.draw(&context, Self.figure, x0: 0, y0: top, cell: px, alpha: 1)
                // O coração sai do bonequinho: sobe, pulsa e some um pouco no alto.
                let rise = t.truncatingRemainder(dividingBy: 1.6) / 1.6
                let beat = 1 + 0.18 * (0.5 - 0.5 * cos(t * .pi / 0.52))
                Self.draw(&context, Self.heart, x0: 13 * px, y0: top + px - rise * 3 * px, cell: px * beat, alpha: 1 - rise * 0.35)
            }
        }
        .frame(width: 132, height: 96)
        .accessibilityElement()
        .accessibilityLabel(AureaText.t("privacy_mascot_desc"))
    }

    private static func draw(_ context: inout GraphicsContext, _ rows: [String], x0: CGFloat, y0: CGFloat,
                             cell: CGFloat, alpha: Double) {
        for (r, line) in rows.enumerated() {
            for (c, ch) in line.enumerated() {
                guard let color = Self.color(ch) else { continue }
                let rect = CGRect(x: x0 + CGFloat(c) * cell, y: y0 + CGFloat(r) * cell, width: cell + 0.5, height: cell + 0.5)
                context.fill(Path(rect), with: .color(color.opacity(alpha)))
            }
        }
    }
}

private struct CreatorWelcome<Content: View>: View {
    /// Versão do texto de privacidade/termos aceito (o build em que mudou).
    static var currentConsent: Int { 2181 }
    @AppStorage("consentVersion") private var consentVersion = 0
    @AppStorage("creatorWelcomeOpened") private var openedOld = 0
    /// 0.5.4 (pedido do dono, 14/11/2026): a tela "siga" volta para TODOS, mesmo quem já
    /// seguiu, agora com os perfis do Aurea. Subir `currentSocial` faz ela aparecer de novo.
    static var currentSocial: Int { 54 }
    @AppStorage("socialVersion") private var socialVersion = 0
    @AppStorage("socialOpened54") private var opened = 0
    private static var profiles: [(String, String)] { [
        ("TikTok @ruanzitwo", "https://www.tiktok.com/@ruanzitwo"),
        ("Instagram @ofruanzitwo", "https://www.instagram.com/ofruanzitwo/"),
        ("Instagram @aureaediting", "https://www.instagram.com/aureaediting/"),
        ("TikTok @aurea.video", "https://www.tiktok.com/@aurea.video"),
    ] }
    private var allOpened: Int { (1 << Self.profiles.count) - 1 }
    @Environment(\.openURL) private var openURL
    @State private var failed = false
    @ViewBuilder var content: () -> Content
    private var testing: Bool {
#if DEBUG
        return ProcessInfo.processInfo.environment["AUREA_PARITY_SCENE"] != nil
#else
        return false
#endif
    }
    var body: some View {
        // 0.1.7 BETA 3: privacidade + termos com o bonequinho (par do Android,
        // MainActivity.CreatorWelcome), uma vez a todos.
        if consentVersion < Self.currentConsent && !testing {
            VStack(alignment: .leading, spacing: 16) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 12) {
                        PrivacyMascot().frame(maxWidth: .infinity)
                        Text(AureaText.t("privacy_title")).font(.title2).bold()
                        Text(AureaText.t("privacy_body")).font(.body)
                        Text(AureaText.t("consent_title")).font(.title3).bold().padding(.top, 12)
                        Text(AureaText.t("consent_body")).font(.body)
                        Text(AureaText.t("terms_liability")).font(.body)
                    }.frame(maxWidth: .infinity, alignment: .leading)
                }
                Button(AureaText.t("consent_accept")) { consentVersion = Self.currentConsent }
                    .buttonStyle(.borderedProminent).frame(maxWidth: .infinity, minHeight: 44)
                    .accessibilityIdentifier("welcome.consent.accept")
            }.padding(24).background(Color.black)
        }
        else if socialVersion >= Self.currentSocial || testing { content() }
        else {
            // App Store: abrir perfis não pode ser condição para usar o app (diretriz da loja);
            // a tela aparece para todos, com "Continuar".
            VStack(alignment: .leading, spacing: 20) {
                Text(AureaText.t("social_title")).font(.title)
                Text(AureaText.t("social_body_054_store"))
                ForEach(Array(Self.profiles.enumerated()), id: \.offset) { i, p in
                    profile(p.0, p.1, bit: 1 << i)
                }
                if failed { Text(AureaText.t("social_open_error")).foregroundStyle(.red) }
                Button(AureaText.t("social_continue")) { socialVersion = Self.currentSocial }
                    .frame(maxWidth: .infinity, minHeight: 44)
                    .accessibilityIdentifier("welcome.social.continue")
            }.padding(24).frame(maxWidth: .infinity, maxHeight: .infinity).background(Color.black)
            .onChange(of: opened) { value in if value == allOpened { socialVersion = Self.currentSocial } }
        }
    }
    private func profile(_ title: String, _ address: String, bit: Int) -> some View {
        Button(title) {
            guard let url = URL(string: address) else { return }
            openURL(url) { accepted in
                if accepted { opened |= bit; failed = false } else { failed = true }
            }
        }.buttonStyle(.borderedProminent).frame(minHeight: 44).disabled(opened & bit != 0)
    }
}

/// Debug no simulador: pula idioma, criador e conta (só para testar; release e
/// aparelho de verdade nunca pulam).
var skipEntryScreensForTesting: Bool {
    #if DEBUG && targetEnvironment(simulator)
    return true
    #else
    return false
    #endif
}

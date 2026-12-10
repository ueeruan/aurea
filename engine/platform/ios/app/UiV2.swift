import Foundation
import Combine

/// UI v2 (teste), desde 10/12/2026: a interface nova da timeline, do inspetor e dos
/// efeitos, medida contra o Alight Motion (docs/rea). Par do Android: `config/UiV2.kt`.
///
/// - A escolha fica no APARELHO (UserDefaults), nunca no projeto: a v1 abre o mesmo projeto igual.
/// - Só os builds de teste mostram a opção (DEBUG e TestFlight); a App Store nunca liga a v2.
/// - Duas falhas SEGUIDAS com a v2 ligada desligam a v2 sozinhas (`registrarAbertura`).
final class UiV2: ObservableObject {
    static let shared: UiV2 = UiV2()
    static let falhasParaVoltar: Int = 2

    private static let chaveOn: String = "aurea.uiV2.on"
    private static let chaveFalhas: String = "aurea.uiV2.falhasSeguidas"
    private static let chaveVoltou: String = "aurea.uiV2.voltouSozinha"
    private static let chaveUltimaComV2: String = "aurea.uiV2.ultimaAberturaComV2"

    /// O build pode mostrar a opção "Interface nova (teste)".
    static var disponivel: Bool {
        #if DEBUG
        return true
        #else
        // TestFlight: o recibo de teste se chama "sandboxReceipt" (a App Store não).
        return Bundle.main.appStoreReceiptURL?.lastPathComponent == "sandboxReceipt"
        #endif
    }

    /// Lido pelos componentes da interface: com `false`, tudo se comporta como a v1.
    @Published private(set) var ligada: Bool
    /// A v2 foi desligada sozinha depois de `falhasParaVoltar` falhas seguidas.
    @Published private(set) var voltouSozinha: Bool

    private init() {
        let d: UserDefaults = UserDefaults.standard
        voltouSozinha = d.bool(forKey: UiV2.chaveVoltou)
        ligada = UiV2.disponivel && d.bool(forKey: UiV2.chaveOn) && !d.bool(forKey: UiV2.chaveVoltou)
    }

    /// A opção dos Ajustes. Ligar de novo zera o contador de falhas.
    func escolher(_ on: Bool) {
        guard UiV2.disponivel else { return }
        ligada = on
        voltouSozinha = false
        let d: UserDefaults = UserDefaults.standard
        d.set(on, forKey: UiV2.chaveOn)
        d.set(false, forKey: UiV2.chaveVoltou)
        d.set(0, forKey: UiV2.chaveFalhas)
        d.set(on, forKey: UiV2.chaveUltimaComV2)
    }

    /// Chamado pelo CrashReporter depois de ler os marcadores da sessão anterior:
    /// `falhasNovas` é quantos crashes novos ele achou. Conta só as sessões com a v2
    /// ligada; uma abertura limpa zera a sequência. Sempre na thread principal.
    func registrarAbertura(falhasNovas: Int) {
        guard UiV2.disponivel else { return }
        let d: UserDefaults = UserDefaults.standard
        let anteriorComV2: Bool = d.bool(forKey: UiV2.chaveUltimaComV2)
        var falhas: Int = 0
        if anteriorComV2 && falhasNovas > 0 { falhas = d.integer(forKey: UiV2.chaveFalhas) + 1 }
        let voltar: Bool = ligada && falhas >= UiV2.falhasParaVoltar
        if voltar {
            ligada = false
            voltouSozinha = true
        }
        d.set(voltar ? 0 : falhas, forKey: UiV2.chaveFalhas)
        d.set(voltouSozinha, forKey: UiV2.chaveVoltou)
        d.set(ligada, forKey: UiV2.chaveUltimaComV2)
    }
}

/// UI v2 (teste): o teclado numérico abre DENTRO do painel de baixo (par do Android,
/// Panels.kt), nunca por cima da timeline. O `ContextSheet` avisa quando está à vista;
/// sem ele (painel fechado, outra tela), o teclado continua sendo a folha de sempre.
final class UiV2KeypadHost: ObservableObject {
    static let shared: UiV2KeypadHost = UiV2KeypadHost()
    @Published var inlineVisible: Bool = false
}

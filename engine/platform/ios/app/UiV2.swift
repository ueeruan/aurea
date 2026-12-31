import Foundation
import Combine

/// UI v2 (teste), desde 10/12/2026: a interface nova da timeline, do inspetor e dos
/// efeitos, medida contra o Alight Motion (docs/rea). Par do Android: `config/UiV2.kt`.
///
/// - A escolha fica no APARELHO (UserDefaults), nunca no projeto: a v1 abre o mesmo projeto igual.
/// - Desde a 1.2.0 (13/12/2026, aprovada pelo dono) todos os builds abrem com a v2; os Ajustes voltam à v1.
/// - Duas falhas SEGUIDAS com a v2 ligada desligam a v2 sozinhas (`registrarAbertura`).
final class UiV2: ObservableObject {
    static let shared: UiV2 = UiV2()
    static let falhasParaVoltar: Int = 2

    private static let chaveOn: String = "aurea.uiV2.on"
    private static let chaveFalhas: String = "aurea.uiV2.falhasSeguidas"
    private static let chaveVoltou: String = "aurea.uiV2.voltouSozinha"
    private static let chaveUltimaComV2: String = "aurea.uiV2.ultimaAberturaComV2"
    private static let chaveAnimClassica: String = "aurea.uiV2.animacaoClassica"
    private static let chaveMacReparado: String = "aurea.uiV2.macReparado127"

    /// O build pode mostrar a opção "Interface nova (teste)".
    /// 1.2.0 (13/12/2026): o dono aprovou a v2 — vale para todos os builds, inclusive a App Store.
    static var disponivel: Bool { true }

    /// Lido pelos componentes da interface: com `false`, tudo se comporta como a v1.
    @Published private(set) var ligada: Bool
    /// A v2 foi desligada sozinha depois de `falhasParaVoltar` falhas seguidas.
    @Published private(set) var voltouSozinha: Bool
    /// Relatório #23 (1.2.0): "Animação clássica" — com a v2 ligada, a interação de animar
    /// volta à da v1 (timeline sem inércia e sem ímã no cabeçote, prazos de toque longo da v1,
    /// teclado numérico na folha, sem toque duplo que zera, prévia que se ajusta ao painel e
    /// painel que não fecha arrastando). Ligada por padrão; o visual da v2 continua.
    @Published private(set) var animacaoClassica: Bool
    /// Os gestos de animar da v2: só com a v2 ligada e a "Animação clássica" desligada.
    var animV2: Bool { ligada && !animacaoClassica }

    private init() {
        let d: UserDefaults = UserDefaults.standard
        // 1.2.7 (MacBook sem as alças de aparar): até a 1.2.6 sair com ⌘Q contava como queda e
        // duas saídas desligavam a v2. Uma vez por Mac, a v2 desligada sozinha volta.
        if ProcessInfo.processInfo.isiOSAppOnMac && !d.bool(forKey: UiV2.chaveMacReparado) {
            d.set(true, forKey: UiV2.chaveMacReparado)
            d.set(false, forKey: UiV2.chaveVoltou)
            d.set(0, forKey: UiV2.chaveFalhas)
        }
        voltouSozinha = d.bool(forKey: UiV2.chaveVoltou)
        // Sem escolha gravada, a v2 vem ligada (padrão da 1.2.0); a opção dos Ajustes volta à v1.
        let escolhida: Bool = d.object(forKey: UiV2.chaveOn) == nil ? true : d.bool(forKey: UiV2.chaveOn)
        ligada = UiV2.disponivel && escolhida && !d.bool(forKey: UiV2.chaveVoltou)
        animacaoClassica = d.object(forKey: UiV2.chaveAnimClassica) == nil ? true : d.bool(forKey: UiV2.chaveAnimClassica)
    }

    /// A opção "Animação clássica" (relatório #23). Fica no aparelho, como a v2.
    func escolherAnimacaoClassica(_ on: Bool) {
        animacaoClassica = on
        UserDefaults.standard.set(on, forKey: UiV2.chaveAnimClassica)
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

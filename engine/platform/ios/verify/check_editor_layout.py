"""Testes da matemática das zonas do editor no iOS (Theme.swift `EditorLayout`).

O alvo do app não tem target de teste de unidade; este script recorta do
Theme.swift as peças PURAS (`SheetContent`, `EditorMetrics`, `EditorLayout` e o
`clamped(to:)`), compila com `swiftc` junto com os casos abaixo e roda. Os casos
são os mesmos do `EditorLayoutTest.kt` do Android: tablet EM PÉ usa o layout do
celular ("a UI inteira sumiu" no iPad 13" era o layout largo em pé), deitado usa
o largo, e todas as zonas ficam visíveis e somam a tela.

Sem `swiftc` (Windows), confere os contratos no código-fonte. A execução
da geometria fica para o CI (macOS).
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
THEME = ROOT / 'engine/platform/ios/app/Theme.swift'


def block(source: str, header: str) -> str:
    start = source.find(header)
    if start < 0:
        raise SystemExit(f'check_editor_layout: "{header}" sumiu do Theme.swift')
    depth = 0
    for i in range(source.index('{', start), len(source)):
        if source[i] == '{':
            depth += 1
        elif source[i] == '}':
            depth -= 1
            if depth == 0:
                return source[start:i + 1]
    raise SystemExit(f'check_editor_layout: bloco "{header}" sem fim')


CASES = r'''
var failures = 0
func check(_ ok: Bool, _ what: @autoclosure () -> String) {
    if !ok { failures += 1; print("FALHOU: " + what()) }
}
func near(_ a: CGFloat, _ b: CGFloat, _ tol: CGFloat = 0.01) -> Bool { abs(a - b) <= tol }

// Tamanhos em pt da área do editor (sem barras do sistema): iPad mini, Air 11",
// Pro 11", Pro 13" (1024 e 1032 de largura) e um tablet Android grande.
let portraitTablets: [(CGFloat, CGFloat)] = [(744, 1089), (820, 1136), (834, 1150), (800, 1208),
                                              (1024, 1322), (1032, 1332), (1280, 1700)]
for (w, h) in portraitTablets {
    check(!EditorLayout.isWide(w, h), "\(w)x\(h) em pé deveria usar o layout do celular")
    check(EditorLayout.isWide(h, w), "\(h)x\(w) deitado deveria usar o layout largo")
}
check(!EditorLayout.isWide(390, 780), "celular em pé não é largo")
check(EditorLayout.isWide(844, 390), "celular deitado (≥ 600) é largo")
check(EditorLayout.isWide(560, 320), "celular deitado usa folha lateral")
check(!EditorLayout.isWide(1000, 1000), "janela quadrada fica empilhada")
check(near(EditorLayout.topBar, 42) && near(EditorLayout.transport, 46), "barras da referência")
check(near(EditorLayout.bottomZone(), 284) && near(EditorLayout.bottomZoneHeight, 284)
      && near(EditorLayout.layerPanel(), 200), "zona base e painel compacto da camada")
check(near(EditorLayout.timelineFocusHeight(fontScale: 1), 84) && near(EditorLayout.timelineFocusHeight(fontScale: 1), EditorLayout.timelineFocus),
      "régua de 42, linha de 32 e folga de 10 em 1×")
check(near(EditorLayout.timelineFocusHeight(fontScale: 1.5), 103), "faixa de foco de 103 com fonte 150 %")
check(near(EditorLayout.wideAddContent(250), 250) && near(EditorLayout.wideAddContent(575), 340),
      "galeria lateral usa o espaço disponível até 340")

func targetZone(_ content: SheetContent) -> CGFloat {
    switch content {
    case .dock: return 284
    case .panel: return 452
    case .adding: return 458
    default: return 284
    }
}

func fittedZone(_ content: SheetContent, _ total: CGFloat) -> CGFloat {
    let available = total - 88
    return min(targetZone(content), available - min(96, available * 0.25))
}

let contents: [SheetContent] = [.none, .addBar, .dock, .panel, .curve, .batch, .adding, .hint]
for h in [CGFloat(640), 700, 760, 780, 844, 900, 960] {
    for content in contents {
        let m = EditorLayout.solve(total: h, content: content, fullscreen: false, width: 375, aspect: 9.0 / 16.0)
        let zone = fittedZone(content, h)
        check(near(m.preview, h - 88 - zone), "\(h) \(content): altura da prévia")
        check(near(m.total, h), "\(h) \(content): soma \(m.total)")
        check(near(m.zone, zone), "\(h) \(content): zona \(m.zone)")
    }
    let bar = EditorLayout.solve(total: h, content: .addBar, fullscreen: false)
    check(!bar.overlay && near(bar.timeline, 214) && near(bar.sheet, 70), "sem camada: timeline 214 + barra 70")
    let adding = EditorLayout.solve(total: h, content: .adding, fullscreen: false)
    let gallery = EditorLayout.addContent(adding)
    check(!adding.overlay && near(adding.sheet, 70) && near(gallery, h == 640 ? 338 : 340)
          && near(adding.timeline - gallery, 48), "galeria conserva a barra e uma faixa de timeline")
    for content in [SheetContent.dock, .panel, .curve] {
        let m = EditorLayout.solve(total: h, content: content, fullscreen: false)
        let height = targetZone(content) - 84
        check(m.overlay && near(m.timeline, height + 84) && near(m.sheet, height) && near(m.visibleTimeline, 84),
              "\(content): folha de \(height) com a linha em foco à vista")
    }
    let batch = EditorLayout.solve(total: h, content: .batch, fullscreen: false)
    check(near(batch.sheet, 132) && near(batch.timeline, 152), "seleção múltipla empilhada dentro da zona")
}
// 0.3.3 recursos: a divisa palco/timeline voltou (par do EditorLayoutTest.kt).
for h in [CGFloat(640), 700, 760, 780, 844, 900, 960] {
    let ws = h - EditorLayout.topBar - EditorLayout.transport
    check(near(EditorLayout.maxPreview(h), ws - EditorLayout.zoneMin), "\(h): maxPreview com zona mínima de 180")
    let up = h - 372 - 100   // a timeline subiu 100
    let upBar = EditorLayout.solve(total: h, content: .addBar, fullscreen: false, preferred: up)
    check(near(upBar.preview, up) && near(upBar.zone, 384) && near(upBar.timeline, 314) && near(upBar.sheet, 70) && near(upBar.total, h),
          "\(h) divisa subindo: timeline 314 + barra 70")
    let upDock = EditorLayout.solve(total: h, content: .dock, fullscreen: false, preferred: up)
    check(upDock.overlay && near(upDock.preview, up) && near(upDock.sheet, 200) && near(upDock.total, h),
          "\(h) doca com a divisa subindo: altura compacta de 200")
    for content in [SheetContent.panel, .curve] {
        let m = EditorLayout.solve(total: h, content: content, fullscreen: false, preferred: up)
        let zone = max(384, fittedZone(content, h))
        check(m.overlay && near(m.preview, h - 88 - zone) && near(m.sheet, zone - 84)
              && near(m.visibleTimeline, 84) && near(m.total, h),
              "\(h) \(content) divisa subindo: faixa de foco à vista")
    }
    for font in [CGFloat(1), 1.3, 2] {
        for pref in [CGFloat(0), 120, h - 372 - 200, h - 372 + 60] {
            for content in [SheetContent.panel, .curve] {
                let m = EditorLayout.solve(total: h, content: content, fullscreen: false, preferred: pref, fontScale: font)
                // 0.3.6: até o teto do painel; passando dele, a timeline fica com o resto.
                check(m.overlay && near(m.visibleTimeline, max(EditorLayout.timelineFocusHeight(fontScale: font), m.zone - EditorLayout.panelMax(fontScale: font)))
                      && m.sheet >= 200
                      && m.sheet <= EditorLayout.panelMax(fontScale: font) + 0.01 && near(m.total, h),
                      "\(h) fonte \(font) divisa \(pref) \(content): painel até logo abaixo da linha em foco, no teto")
            }
        }
    }
    let down = h - 372 + 60  // a timeline desceu 60
    let downBar = EditorLayout.solve(total: h, content: .addBar, fullscreen: false, preferred: down)
    check(near(downBar.preview, down) && near(downBar.zone, 224) && near(downBar.timeline, 154) && near(downBar.total, h),
          "\(h) divisa descendo: timeline 154 + barra 70")
    for content in [SheetContent.dock, .panel, .curve, .adding] {
        let m = EditorLayout.solve(total: h, content: content, fullscreen: false, preferred: down)
        let zone = fittedZone(content, h)
        check(near(m.preview, h - 88 - zone) && near(m.zone, zone) && near(m.total, h),
              "\(h) \(content) divisa descendo: painel aberto recebe a zona inteira")
    }
    let tall = EditorLayout.solve(total: h, content: .addBar, fullscreen: false, preferred: 10_000)
    check(near(tall.preview, EditorLayout.maxPreview(h)) && near(tall.timeline, EditorLayout.timelineMin), "\(h): divisa presa no topo")
    let short = EditorLayout.solve(total: h, content: .none, fullscreen: false, preferred: 1)
    check(near(short.preview, EditorLayout.previewMin) && near(short.total, h), "\(h): divisa presa no piso")
    check(near(EditorLayout.solve(total: h, content: .addBar, fullscreen: false, preferred: 0).preview, h - 372), "\(h): 0 = automática")
}
for height in [CGFloat(240), 320, 480, 568] {
    for content in contents {
        for pref in [CGFloat(1), 200, 10_000] {
            let m = EditorLayout.solve(total: height, content: content, fullscreen: false, preferred: pref)
            check(near(m.total, height) && m.preview > 0 && m.timeline >= 0 && m.sheet >= 0, "tela curta \(height) com divisa \(pref)")
            if m.overlay { check(m.sheet <= m.timeline, "painel maior que a zona em \(height) com divisa") }
        }
    }
}
let bigFont = EditorLayout.solve(total: 900, content: .panel, fullscreen: false, fontScale: 1.5)
check(near(bigFont.sheet, 388) && near(bigFont.timeline, 491) && near(bigFont.visibleTimeline, 103) && near(bigFont.preview, 321),
      "fonte 150 %: inspetor de 388 com a faixa de foco de 103")
let oneRowDock = EditorLayout.solve(total: 780, content: .dock, fullscreen: false, dockRows: 1)
let twoRowDock = EditorLayout.solve(total: 780, content: .dock, fullscreen: false)
check(near(oneRowDock.sheet, EditorLayout.dockHeight(rows: 1)) && near(twoRowDock.sheet, 200)
      && near(oneRowDock.preview, twoRowDock.preview), "doca de uma fileira conserva a prévia")

for (w, h) in portraitTablets {
    for content in contents {
        let aspects: [CGFloat] = [0, 9.0 / 16.0, 16.0 / 9.0, 1]
        for aspect in aspects {
            let m = EditorLayout.solve(total: h, content: content, fullscreen: false,
                                       width: w - 2 * EditorLayout.previewSideMargin, aspect: aspect)
            let label = "\(w)x\(h) \(content) aspecto \(aspect)"
            check(near(m.topBar, EditorLayout.topBar), "\(label): topo \(m.topBar)")
            check(near(m.transport, EditorLayout.transport), "\(label): transporte \(m.transport)")
            check(m.preview >= EditorLayout.previewMin, "\(label): palco \(m.preview)")
            check(near(m.zone, targetZone(content)), "\(label): zona \(m.zone)")
            check(near(m.total, h), "\(label): zonas somam \(m.total), tela \(h)")
        }
    }
    // Deitado: a coluna do palco e a folha lateral cabem.
    let timeline = EditorLayout.wideTimeline(w)
    var preview: CGFloat = w - EditorLayout.topBar - EditorLayout.transport
    preview -= EditorLayout.strip + timeline + EditorLayout.addBar
    check(timeline >= 88 && timeline <= 280, "\(h)x\(w) deitado: timeline \(timeline)")
    check(preview >= EditorLayout.previewMin, "\(h)x\(w) deitado: palco \(preview)")
    let sheet = EditorLayout.wideSheetWidth(h)
    check(sheet >= 240 && sheet <= 460 && h - sheet > 400, "\(h)x\(w) deitado: folha \(sheet)")
}
for height in [CGFloat(240), 320, 480, 640, 960] {
    for scale in [CGFloat(1), 1.3, 2] {
        for content in contents {
            let m = EditorLayout.solve(total: height, content: content, fullscreen: false, width: 320, aspect: 16.0 / 9.0, fontScale: scale)
            check(near(m.total, height), "tela curta \(height), fonte \(scale): soma \(m.total)")
            check(m.preview > 0 && m.timeline >= 0 && m.sheet >= 0, "altura negativa em \(height)")
            if m.overlay { check(m.sheet <= m.timeline, "painel maior que a zona em \(height)") }
        }
    }
}
if failures > 0 { print("check_editor_layout: \(failures) falha(s)"); exit(1) }
print("check_editor_layout: OK")
'''


def main() -> int:
    source = THEME.read_text(encoding='utf-8')
    wide = re.search(r'static func isWide\(_ width: CGFloat, _ height: CGFloat\) -> Bool \{\s*(.*?)\s*\}', source, re.S)
    if not wide or re.sub(r'[\s()]+', '', wide.group(1)) != 'width>=520&&width>height&&height<600||width>=900&&width>height':
        print('check_editor_layout: divergência na regra responsiva entre plataformas')
        return 1
    swift_chrome = THEME.with_name('DesignSystem.swift').read_text(encoding='utf-8')
    android_chrome = (ROOT / 'android/app/src/main/java/com/aurea/aurea/editor/panels/PanelChrome.kt').read_text(encoding='utf-8')
    tab_strip = block(swift_chrome, 'private var tabStrip: some View')
    if ('ForEach(Array(tabs.enumerated())' not in tab_strip
            or 'ScrollView(.horizontal' not in tab_strip
            or 'Text(shown.label)' not in tab_strip
            or 'InspectorTabs(tabs, selectedTab, onTab)' not in android_chrome):
        print('check_editor_layout: a moldura precisa receber todas as abas nos dois sistemas')
        return 1
    swiftc = shutil.which('swiftc')
    if not swiftc:
        print('check_editor_layout: contratos de janela e abas OK. Geometria Swift pendente de swiftc.')
        return 0
    sheet = re.search(r'^enum SheetContent \{[^\n]*\}', source, re.M)
    if not sheet:
        raise SystemExit('check_editor_layout: "enum SheetContent" sumiu do Theme.swift')
    program = '\n\n'.join([
        'import CoreGraphics\nimport Foundation',
        sheet.group(0),
        block(source, 'struct EditorMetrics {'),
        block(source, 'enum EditorLayout {'),
        block(source, 'extension Comparable {'),
        CASES,
    ])
    with tempfile.TemporaryDirectory() as tmp:
        main_swift = Path(tmp) / 'main.swift'
        main_swift.write_text(program, encoding='utf-8')
        exe = Path(tmp) / 'check_editor_layout'
        built = subprocess.run([swiftc, '-O', str(main_swift), '-o', str(exe)])
        if built.returncode != 0:
            print('check_editor_layout: o recorte do Theme.swift não compilou sozinho')
            return built.returncode
        return subprocess.run([str(exe)]).returncode


if __name__ == '__main__':
    sys.exit(main())

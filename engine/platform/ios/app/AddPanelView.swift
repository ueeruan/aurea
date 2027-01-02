// =============================================================================
//  Aurea / platform / ios / app / AddPanelView.swift
//
//  Omega 0.3.2, área 08 (adicionar): o conteúdo do botão aberto na barra de
//  adicionar, EMBUTIDO acima dela (193 pt; a barra do AUREA fica, sem "+").
//  Forma em páginas, faixas rápidas de mídia e áudio (MediaBrowserView.swift,
//  AudioBrowserView.swift), Elemento em grade (com Grupo vazio e
//  Elemento/Projeto), Presets como faixa de modelos, Vetor e 3D em grade de
//  objetos. Par de editor/AddLayerPanel.kt (Android): ids iguais.
//  A barra rolável do editor também mora aqui, no fim do arquivo.
// =============================================================================
import SwiftUI
import UIKit
import UniformTypeIdentifiers

// MARK: - Papéis de cor (Omega adicionar; derivados dos tons que todo tema tem)
extension AureaColors {
    /// Fundo do painel de adicionar e dos navegadores (A9).
    static var addPanel: Color { editorPanel }
    /// Prévia do navegador, divisores e células apertadas (A11).
    static var addPanelDeep: Color { background }
    /// Fundo da miniatura sem imagem e das células de ação (S8).
    static var addTile: Color { border }
    /// Barra de controle do navegador de mídia (S7).
    static var addControlBar: Color { chipHigh }
    /// Véu leve sobre miniaturas (#11000000), barra "+" do áudio (#32000000),
    /// faixa de título (27 %) e chip do nome (40 %).
    static let addScrimSoft = Color.black.opacity(0x11 / 255.0)
    static let addScrimBar = Color.black.opacity(0x32 / 255.0)
    static let addTitleScrim = Color.black.opacity(0.27)
    static let addChipScrim = Color.black.opacity(0.4)
    /// Selo "NOVO" e o texto escuro dele.
    static let addNewBadge = Color(hex: 0xFFCD4B)
    static let addOnNewBadge = Color(hex: 0x1F2238)
    /// Página "Exportar e compartilhar" (clara no Omega, D1).
    static var exportPage: Color { background }
    static var exportCard: Color { surface }
    static var exportText: Color { text }
    static var exportHint: Color { muted }
    static var exportLine: Color { editorBarLine }
    static var exportPrimary: Color { accent }
    static var exportOnPrimary: Color { onAccent }
    /// Seta e ⓘ das linhas (#a4a4a4 no Omega).
    static var exportAction: Color { muted }
    /// Página do resultado (azul-marinho) e os botões dela (S9).
    static var exportResult: Color { background }
    static var exportResultButton: Color { chipHigh }
    /// Véu do progresso sobre a página (50 %).
    static let exportScrim = Color.black.opacity(0.5)
}

/// Preferências de interface do adicionar (não são do projeto).
enum OmegaAddPrefs {
    static let defaults = UserDefaults.standard
    static func bool(_ key: String) -> Bool { defaults.bool(forKey: "omega.add." + key) }
    static func set(_ value: Any?, _ key: String) { defaults.set(value, forKey: "omega.add." + key) }
    static func string(_ key: String) -> String? { defaults.string(forKey: "omega.add." + key) }
    static func strings(_ key: String) -> [String] { defaults.stringArray(forKey: "omega.add." + key) ?? [] }
    static func int(_ key: String) -> Int { defaults.integer(forKey: "omega.add." + key) }
}

// MARK: - O painel embutido (P0-1)

/// A galeria da categoria aberta, com título e botão de fechar fora da rolagem.
struct AddPanelView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    /// A aba 3D sem caixas (31/12/2026): "Mais" aberto no lugar das formas.
    @State private var more3D = false

    var body: some View {
        let category = shell.addCategory
        let min3D: Bool = category == 5 && AureaSkin.on && !model.usesStudio
        let title: String = min3D ? (more3D ? "amin_more" : "studio_shapes") : ShellAddCategories.all[category].0
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                if min3D && more3D {
                    Button { more3D = false } label: {
                        CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: 18, color: AureaColors.text).mirrorsInRtl()
                            .frame(width: 32, height: 44, alignment: .leading).contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(AureaText.t("shape3d_back"))
                    .accessibilityIdentifier("add.model3d.back")
                } else if !min3D {
                    AddBarIcon(category: category, size: 21, color: AureaSkin.on ? AureaColors.text : AureaColors.accent).accessibilityHidden(true)
                }
                Text(AureaText.t(title))
                    .font(.aurea(size: 17, weight: .semibold))
                    .foregroundStyle(AureaColors.text)
                    .accessibilityAddTraits(.isHeader)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Button(action: close) {
                    CupertinoGlyph.text(CupertinoGlyph.Xmark, size: 16, color: AureaSkin.on ? AureaColors.text : AureaColors.muted)
                        .aureaDisc()
                        .frame(width: 52, height: 52).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(AureaText.t("editor_fechar_adicionar"))
                .accessibilityIdentifier("add.close")
            }
            .padding(.leading, 16).background(AureaSkin.on ? Color.clear : AureaColors.editorBar)
            content
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .accessibilityElement(children: .contain)
                .accessibilityIdentifier("editor.addPanel")
        }
        .background(AureaSkin.on ? AureaSkin.panel : AureaColors.surface)
        .clipShape(RoundedRectangle(cornerRadius: AureaSkin.radius(16, 24)))
        .overlay { if !AureaSkin.on { RoundedRectangle(cornerRadius: 16).strokeBorder(AureaColors.editorBarLine).allowsHitTesting(false) } }
        .padding(.horizontal, 8).padding(.vertical, 4)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("add.panel")
    }

    @ViewBuilder private var content: some View {
        switch shell.addCategory {
        case 0: ShapesPagerView(close: close)
        case 1: MediaStripView(close: close)
        case 2: AudioStripView(close: close)
        case 3:
            ObjectGridView(cells: [ObjectCell(label: AureaText.t("sh_add_tab_text"), tag: "add.text", glyph: CupertinoGlyph.Textformat) {
                _ = model.addText(); close()
            }])
        case ShellAddCategories.textPresets: TextPresetStripView(close: close)
        case 4: ElementGridView(close: close)
        case 5: Model3DGridView(close: close, minimal: AureaSkin.on && !model.usesStudio, more: $more3D)
        case 6:
            ObjectGridView(cells: [ObjectCell(label: AureaText.t("editor_mao_livre"), tag: "add.draw.freehand", glyph: ShellGlyph.Scribble) {
                close(); model.addVector(0, freehand: true)
            }])
        default: VectorGridView(close: close)
        }
    }

    private func close() { model.showAddLayer = false }
}

/// Pede um seletor à raiz do editor (`AddLayerPickers`) depois de fechar o painel.
@MainActor func omegaRequestPicker(_ model: AureaModel, _ shell: ShellPresentation, _ kind: ShellAddPicker) {
    model.showAddLayer = false
    shell.addPicker = kind
}

// MARK: - Grade de objetos (Elemento, Vetor, 3D)

struct ObjectCell: Identifiable {
    var id: String { tag }
    let label: String
    let tag: String
    var glyph: Character? = nil
    var tint: Color? = nil
    var icon: AnyView? = nil
    /// 0.5.4: recurso pago sem o acesso (Texto 3D): o cadeado do Hyper no fim da célula.
    var locked = false
    let action: () -> Void
}

struct ObjectGridView: View {
    let cells: [ObjectCell]
    var footer: String? = nil
    var warning: String? = nil


    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 148), spacing: 8)], spacing: 8) {
                    ForEach(cells) { cell in ObjectCellView(cell: cell) }
                }
                if let footer {
                    Text(footer).font(.aurea(size: 11)).foregroundStyle(AureaColors.muted)
                        .fixedSize(horizontal: false, vertical: true).padding(.horizontal, 6).padding(.vertical, 6)
                }
                if let warning {
                    Text(warning).font(.aurea(size: 11)).foregroundStyle(AureaColors.warning)
                        .fixedSize(horizontal: false, vertical: true).padding(.horizontal, 6).padding(.vertical, 2)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(12)
        }
    }
}

private struct ObjectCellView: View {
    let cell: ObjectCell
    var body: some View {
        Button(action: cell.action) {
            HStack(spacing: 10) {
                if let icon = cell.icon { icon.frame(width: 22, height: 22) }
                else if let glyph = cell.glyph { CupertinoGlyph.text(glyph, size: 22, color: cell.tint ?? AureaColors.accent).frame(width: 22, height: 22) }
                Text(cell.label).font(.aurea(size: 13, weight: .medium)).foregroundStyle(AureaColors.text)
                    .lineLimit(2).truncationMode(.tail)
                Spacer(minLength: 0)
                if cell.locked { HyperLockBadge() }
            }
            .padding(.horizontal, 12).padding(.vertical, 8)
            .frame(maxWidth: .infinity, minHeight: 62)
            .background(AureaSkin.on ? AureaSkin.tile : AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: AureaSkin.radius(12, 15)))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(cell.label)
        .accessibilityIdentifier(cell.tag)
    }
}

// MARK: - Forma em páginas (P0-2)

/// Presets de `Engine::add_shape` na ordem de leitura (a mesma do Android).
private let omegaShapes: [(Int, String)] = [
    (0, "sh_shape_circle"), (10, "sh_shape_square"), (1, "sh_shape_rounded"), (12, "sh_shape_capsule"),
    (4, "sh_shape_triangle"), (14, "sh_shape_right_triangle"), (6, "editor_poligono"), (11, "editor_estrela"),
    (2, "sh_shape_cross"), (3, "sh_shape_ring"), (5, "sh_shape_slice"), (7, "sh_shape_flower"), (8, "sh_shape_arrow"),
    (16, "sh_shape_pentagon"), (15, "sh_shape_octagon"), (17, "sh_shape_trapezoid"), (18, "sh_shape_parallelogram"),
    (19, "sh_shape_star4"), (20, "sh_shape_star6"), (21, "sh_shape_gear"), (22, "sh_shape_double_arrow"),
    (23, "sh_shape_burst"), (24, "sh_shape_line"), (25, "sh_shape_diamond"), (26, "sh_shape_heart"),
    (27, "sh_shape_seal"), (28, "sh_shape_arc"), (29, "sh_shape_bubble"), (30, "sh_shape_bolt"),
    (31, "sh_shape_wave"), (32, "sh_shape_blob"),
    // 0.5.0 (paridade Alight Motion): presets 33 lua e 34 gota (tipos 25 e 26).
    (33, "sh_shape_moon"), (34, "sh_shape_teardrop"),
]

private struct ShapesPagerView: View {
    @EnvironmentObject private var model: AureaModel
    let close: () -> Void
    @State private var page = 0

    var body: some View {
        GeometryReader { geometry in
            let usable = max(1, geometry.size.width - 20)
            let cols = max(1, Int(usable / 64))
            let rows = max(1, Int((geometry.size.height - 20) / 62))
            let perPage = cols * rows
            let pages = max(1, (omegaShapes.count + perPage - 1) / perPage)
            let cellWidth = usable / CGFloat(cols)
            VStack(spacing: 0) {
                TabView(selection: $page) {
                    ForEach(0..<pages, id: \.self) { index in
                        let slice = Array(omegaShapes.dropFirst(index * perPage).prefix(perPage))
                        VStack(spacing: 0) {
                            ForEach(0..<rows, id: \.self) { row in
                                HStack(spacing: 0) {
                                    ForEach(0..<cols, id: \.self) { col in
                                        let at = row * cols + col
                                        ZStack {
                                            if at < slice.count { shapeCell(slice[at].0, AureaText.t(slice[at].1)) }
                                        }.padding(3).frame(width: cellWidth, height: 62)
                                    }
                                }
                            }
                        }
                        .padding(.horizontal, 10)
                        .tag(index)
                    }
                }
                .tabViewStyle(.page(indexDisplayMode: .never))
                .accessibilityIdentifier("add.shape.pager")
                PageDots(count: pages, current: min(page, pages - 1)).accessibilityIdentifier("add.shape.dots")
                    .onChange(of: pages) { page = min(page, $0 - 1) }
            }
            .padding(.vertical, 5)
        }
    }

    private func shapeCell(_ preset: Int, _ label: String) -> some View {
        Button { model.addShape(UInt32(preset)); close() } label: {
            VStack(spacing: 3) {
                AureaColors.text.opacity(0.85)
                    .mask(ShellShapeGlyph(preset: preset).padding(2))
                    .frame(width: 28, height: 28)
                Text(label).font(.aurea(size: 10, weight: .medium))
                    .foregroundStyle(AureaColors.text).lineLimit(1)
            }
                .padding(.horizontal, 4)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(AureaSkin.on ? AureaSkin.tile : AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: AureaSkin.radius(10)))
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(label)
        .accessibilityIdentifier("add.shape.\(preset)")
    }
}

/// Pontos de página (10 pt de altura), o atual em destaque.
struct PageDots: View {
    let count: Int
    let current: Int
    var body: some View {
        HStack(spacing: 6) {
            ForEach(0..<count, id: \.self) { index in
                Circle().fill(index == current ? AureaColors.accent : AureaColors.text.opacity(0.3)).frame(width: 6, height: 6)
            }
        }
        .frame(height: 10)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("om_add_shape_page", current + 1, count))
    }
}

// MARK: - Células das faixas (Ver tudo, Voltar, ações)

/// As faixas ganham fileiras quando o painel cresce, sem esticar os cartões.
struct AddStripLayout {
    let cell: CGFloat
    let rows: [GridItem]

    init(height: CGFloat) {
        let count = max(1, Int(height / 96))
        let side = height / CGFloat(count)
        cell = side
        rows = Array(repeating: GridItem(.fixed(side), spacing: 0), count: count)
    }

    static func cardSize(_ cell: CGFloat) -> CGFloat { min(104, max(1, cell - 8)) }
}

/// Célula de ação das faixas.
struct StripActionCell: View {
    let cell: CGFloat
    let label: String
    let glyph: Character
    let tag: String
    var tint: Color? = nil
    var badge: String? = nil
    let action: () -> Void
    var body: some View {
        let card = AddStripLayout.cardSize(cell)
        Button(action: action) {
            VStack(spacing: 4) {
                CupertinoGlyph.text(glyph, size: 22, color: tint ?? AureaColors.text)
                Text(label).font(.aurea(size: 12)).foregroundStyle(AureaColors.text)
                    .lineLimit(2).multilineTextAlignment(.center).minimumScaleFactor(0.8)
            }
            .padding(4)
            .frame(width: card, height: card)
            .background(AureaColors.addTile, in: RoundedRectangle(cornerRadius: AureaSkin.radius(10)))
            .overlay(alignment: .topTrailing) {
                if let badge {
                    Text(badge).font(.aurea(size: 7, weight: .bold)).foregroundStyle(AureaColors.addOnNewBadge)
                        .padding(.horizontal, 3).padding(.vertical, 1)
                        .background(AureaColors.addNewBadge, in: RoundedRectangle(cornerRadius: 3)).padding(4)
                }
            }
            .frame(width: cell, height: cell)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(label)
        .accessibilityIdentifier(tag)
    }
}

/// Faixa de título dos cartões: véu preto a 27 %, nome 10 em negrito.
struct TitleStrip: View {
    let title: String
    var body: some View {
        Text(title).font(.aurea(size: 10, weight: .bold)).foregroundStyle(AureaColors.onImage).lineLimit(1)
            .padding(.horizontal, 4).padding(.vertical, 2)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(AureaColors.addTitleScrim)
    }
}

/// Xadrez de 6 pt (fundo transparente dos cartões).
struct CheckerBackground: View {
    var body: some View {
        Canvas { context, size in
            context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(AureaColors.addPanelDeep))
            let cell: CGFloat = 6
            var y: CGFloat = 0, row = 0
            while y < size.height {
                var x: CGFloat = row % 2 == 0 ? 0 : cell
                while x < size.width {
                    context.fill(Path(CGRect(x: x, y: y, width: cell, height: cell)), with: .color(AureaColors.addTile))
                    x += cell * 2
                }
                y += cell; row += 1
            }
        }
    }
}

/// Barra de 42 pt dos navegadores: botão à esquerda (✕ ou ←) e o título centrado.
struct BrowserTopBar<Trailing: View>: View {
    let title: String
    let glyph: Character
    let description: String
    let tag: String
    let action: () -> Void
    @ViewBuilder var trailing: Trailing
    var body: some View {
        VStack(spacing: 0) {
            ZStack {
                Text(title).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1)
                    .padding(.horizontal, 56)
                HStack(spacing: 0) {
                    Button(action: action) {
                        CupertinoGlyph.text(glyph, size: 18, color: AureaColors.text).mirrorsInRtl(CupertinoGlyph.mirrorsInRtl(glyph))
                            .frame(width: 44, height: 42).contentShape(Rectangle())
                    }.buttonStyle(.plain).accessibilityLabel(description).accessibilityIdentifier(tag)
                    Spacer(minLength: 0)
                    trailing
                }
            }
            .frame(height: 42)
            .background(AureaColors.addPanel)
            Rectangle().fill(AureaColors.addPanelDeep).frame(height: 0.5)
        }
    }
}

extension BrowserTopBar where Trailing == EmptyView {
    init(title: String, glyph: Character, description: String, tag: String, action: @escaping () -> Void) {
        self.init(title: title, glyph: glyph, description: description, tag: tag, action: action) { EmptyView() }
    }
}

// MARK: - Elemento (P0-5) e a lista de projetos (P1-6)

/// Câmera, Nulo, Grupo vazio e Elemento/Projeto primeiro (a referência), depois
/// os extras do AUREA. Elemento/Projeto troca o conteúdo pela faixa de projetos.
private struct ElementGridView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    /// Câmera e Nulo moram na barra de baixo; escondidos nela (Personalizar), voltam para cá.
    @ObservedObject private var custom = AppCustomizationStore.shared
    let close: () -> Void
    @State private var projects = false
    @State private var transitions = false

    var body: some View {
        if projects {
            ProjectStripView(close: close) { projects = false }
        } else {
            ObjectGridView(cells: pluginAppended(([
                // Presets de texto e Desenho saíram da barra e moram aqui, ao lado do Vetor.
                ObjectCell(label: AureaText.t("tp_title"), tag: "add.element.textPresets", glyph: CupertinoGlyph.WandStars) {
                    shell.addCategory = ShellAddCategories.textPresets
                },
                ObjectCell(label: AureaText.t("sh_add_tab_draw"), tag: "add.element.draw", glyph: ShellGlyph.Scribble) {
                    close(); model.addVector(0, freehand: true)
                },
                // D6: Câmera aqui (referência) e também na 3D.
                ObjectCell(label: AureaText.t("om_add_camera"), tag: "add.element.camera", glyph: CupertinoGlyph.CameraFill) { model.addCamera(); close() },
                ObjectCell(label: AureaText.t("sh_add_null"), tag: "add.element.null", icon: AnyView(ShellNullGlyph())) { model.addNull(threeD: false); close() },
                ObjectCell(label: AureaText.t("om_add_empty_group"), tag: "add.element.emptyGroup", glyph: CupertinoGlyph.Folder) {
                    model.addEmptyGroup(AureaText.t("om_add_empty_group")); close()
                },
                ObjectCell(label: AureaText.t("om_add_element_project"), tag: "add.element.project", glyph: CupertinoGlyph.SquareStack3dUp) { projects = true },
                ObjectCell(label: AureaText.t("ae_transitions"), tag: "add.element.transitions", glyph: CupertinoGlyph.ArrowLeftRightSquare) {
                    if model.status.playing != 0 { model.pause() }
                    transitions = true
                },
                // Extras do AUREA.
                ObjectCell(label: AureaText.t("particular_title"), tag: "add.element.particles", glyph: CupertinoGlyph.Sparkles, tint: ShellColors.text3D) {
                    close(); model.addParticles(20)   // 20 = Particular (preset Padrão)
                },
                // 0.4.1 (mockup "interface 03"): a aurora boreal pronta, numa camada de ajuste.
                ObjectCell(label: AureaText.t("add_element_aurora"), tag: "add.element.aurora", glyph: CupertinoGlyph.Sparkles, tint: ShellColors.text3D) {
                    close(); model.addAurora()
                },
                ObjectCell(label: AureaText.t("editor_camada_ajuste"), tag: "add.element.adjust", glyph: CupertinoGlyph.WandStars) { close(); model.addAdjustmentLayer() },
                ObjectCell(label: AureaText.t("scene_flare3d"), tag: "add.element.flare", glyph: CupertinoGlyph.Sparkles, tint: ShellColors.text3D) { model.addLight(AureaModel.lightFlare); close() },
                ObjectCell(label: AureaText.t("grid_builder"), tag: "add.element.grid", glyph: CupertinoGlyph.SquareGrid2x2) { model.createGrid(); close() },
                ObjectCell(label: AureaText.t("sh_add_group_selection"), tag: "add.element.group", glyph: CupertinoGlyph.FolderFill) {
                    if model.selection.isEmpty { model.toast = AureaText.t("sh_add_pick_layers_to_group") }
                    else { close(); model.groupSelection() }
                },
                // 0.3.3 barra: o Vetor (pontos, SVG, PSD) não tem vaga na barra nova; mora aqui.
                ObjectCell(label: AureaText.t("sh_add_tab_vector"), tag: "add.element.vector", glyph: CupertinoGlyph.PencilOutline) {
                    shell.addCategory = 7
                },
            ] as [ObjectCell]).filter { !inBar($0.tag) }, close: close))
            .fullScreenCover(isPresented: $transitions) {
                CutTransitionLibraryView(onDismiss: { transitions = false }, onApply: {
                    transitions = false
                    close()
                }).environmentObject(model)
            }
        }
    }

    private func inBar(_ tag: String) -> Bool {
        // A janela do modo Edição não tem a barra: lá a Câmera e o Nulo continuam em Elemento.
        guard !model.usesStudio else { return false }
        let bar = custom.value.addBar.visible
        return (tag == "add.element.camera" && bar.contains(ShellAddCategories.camera))
            || (tag == "add.element.null" && bar.contains(ShellAddCategories.null))
    }
}

/// Atalhos e projetos recentes. Tocar num projeto o insere como camada de grupo.
private struct ProjectStripView: View {
    @EnvironmentObject private var model: AureaModel
    let close: () -> Void
    let back: () -> Void
    @State private var showAll = false

    private var list: [ProjectFile] {
        model.projects.filter { $0.url.path != model.projectURL?.path }.sorted { $0.modified > $1.modified }
    }

    var body: some View {
        GeometryReader { geometry in
            let layout = AddStripLayout(height: geometry.size.height)
            let cell = layout.cell
            ScrollView(.horizontal, showsIndicators: false) {
                LazyHGrid(rows: layout.rows, spacing: 0) {
                    StripActionCell(cell: cell, label: AureaText.t("om_add_view_all"), glyph: CupertinoGlyph.SquareGrid2x2, tag: "add.element.list.viewAll") { showAll = true }
                    StripActionCell(cell: cell, label: AureaText.t("om_add_back"), glyph: CupertinoGlyph.ChevronLeft, tag: "add.element.list.back", action: back)
                    ForEach(list) { file in
                        ProjectCard(file: file, size: AddStripLayout.cardSize(cell)).frame(width: cell, height: cell)
                            .onTapGesture { insert(file) }
                            .accessibilityAddTraits(.isButton)
                            .accessibilityIdentifier("add.element.list.item.\(file.url.deletingPathExtension().lastPathComponent)")
                    }
                    if list.isEmpty {
                        Text(AureaText.t("om_add_project_none")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                            .multilineTextAlignment(.center).frame(width: 160, height: cell)
                    }
                }
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("add.element.list")
        .onAppear { model.refreshProjectList() }
        .fullScreenCover(isPresented: $showAll) {
            ProjectPickerView(list: list, onPick: { file in showAll = false; insert(file) }, onClose: { showAll = false })
                .environmentObject(model)
        }
    }

    private func insert(_ file: ProjectFile) {
        model.insertProjectAsLayer(file.url, title: file.name)
        close()
    }
}

/// Cartão de projeto: miniatura sobre xadrez, faixa de título.
private struct ProjectCard: View {
    let file: ProjectFile
    let size: CGFloat
    var body: some View {
        ZStack(alignment: .bottom) {
            CheckerBackground()
            if let image = UIImage(contentsOfFile: file.thumbnailURL.path) {
                Image(uiImage: image).resizable().scaledToFit()
            }
            TitleStrip(title: file.name)
        }
        .frame(width: size, height: size)
        .clipShape(RoundedRectangle(cornerRadius: 2.5))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("om_add_project_named", file.name))
    }
}

/// "Ver tudo" dos projetos: a lista inteira em tela cheia, só para escolher.
private struct ProjectPickerView: View {
    let list: [ProjectFile]
    let onPick: (ProjectFile) -> Void
    let onClose: () -> Void
    var body: some View {
        VStack(spacing: 0) {
            BrowserTopBar(title: AureaText.t("om_add_element_project"), glyph: CupertinoGlyph.Xmark,
                          description: AureaText.t("editor_fechar"), tag: "add.element.list.close", action: onClose)
            if list.isEmpty {
                Text(AureaText.t("om_add_project_none")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                ScrollView {
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: 96), spacing: 6)], spacing: 6) {
                        ForEach(list) { file in
                            ProjectCard(file: file, size: 96).onTapGesture { onPick(file) }.accessibilityAddTraits(.isButton)
                        }
                    }.padding(6)
                }
            }
        }
        .background(AureaColors.addPanel.ignoresSafeArea())
    }
}

// MARK: - 3D (só no AUREA) e Vetor (P0-7) na grade de objetos

private struct Model3DGridView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    @ObservedObject private var custom = AppCustomizationStore.shared
    let close: () -> Void
    let minimal: Bool
    @Binding var more: Bool
    @State private var shapes = false
    @State private var library = false
    @State private var choosingImage3D = false
    @State private var pickingImage3D = false

    private var shapeCells: [(kind: Int, cell: ObjectCell)] {
        Shape3DState.surfaceKinds.map { kind in
            (kind, ObjectCell(label: AureaText.t(Shape3DState.names[kind]), tag: "shape3d.add.\(kind)", icon: AnyView(Shape3DGlyph(kind: kind))) {
                model.addShape3D(kind: kind); close()
            })
        }
    }

    /// Os seis de "Criar", nesta ordem, com o nome curto de alguns; o resto fica em "Mais".
    private static let createNames: [(tag: String, name: String?)] = [
        ("add.model3d.text", nil), ("add.model3d.image", "amin_photo_3d"), ("add.model3d.file", "amin_my_model"),
        ("add.model3d.terrain", nil), ("add.model3d.cloud", nil),
    ]

    private var minGrid: some View {
        let all: [ObjectCell] = cells
        let taken = Set(Self.createNames.map(\.tag) + ["add.model3d.shapes"])
        let cameraInBar: Bool = custom.value.addBar.visible.contains(ShellAddCategories.camera)
        var create: [ObjectCell] = Self.createNames.compactMap { item in
            guard let cell = all.first(where: { $0.tag == item.tag }) else { return nil }
            guard let name = item.name else { return cell }
            return ObjectCell(label: AureaText.t(name), tag: cell.tag, glyph: cell.glyph, tint: cell.tint, icon: cell.icon, locked: cell.locked, action: cell.action)
        }
        create.append(ObjectCell(label: AureaText.t("amin_more"), tag: "add.model3d.more", glyph: CupertinoGlyph.Ellipsis) { more = true })
        let rest: [ObjectCell] = all.filter { !taken.contains($0.tag) && !($0.tag == "add.model3d.camera" && cameraInBar) }
        return Add3DMinGrid(shapes: shapeCells, create: create, more: rest, moreOpen: more,
                            footer: AureaText.t("sh_add_model_3d_hint"), warning: AureaText.t("model3d_risk_warning"))
    }

    var body: some View {
        if shapes && !minimal {
            ObjectGridView(cells: [ObjectCell(label: AureaText.t("shape3d_back"), tag: "add.model3d.back", glyph: CupertinoGlyph.ChevronLeft) { shapes = false }]
                           + shapeCells.map(\.cell), footer: AureaText.t("shape3d_hint"))
        } else {
            Group {
                if minimal { AnyView(minGrid) }
                else { ObjectGridView(cells: cells, footer: AureaText.t("sh_add_model_3d_hint"), warning: AureaText.t("model3d_risk_warning")) }
            }
            .fullScreenCover(isPresented: $library) {
                ModelLibraryView(actionKey: "model_shop_insert", onUse: { url, name in
                    library = false
                    model.importModelFiles(urls: [url], displayName: name)
                    close()
                }, onClose: { library = false })
            }
            // O seletor de Fotos não abre o app Arquivos, onde costuma estar o PNG sem fundo.
            .confirmationDialog(AureaText.t("image3d_add"), isPresented: $choosingImage3D, titleVisibility: .visible) {
                Button(AureaText.t("image3d_from_photos")) { pickingImage3D = true }
                Button(AureaText.t("image3d_from_files")) {
                    DocumentImportPicker.present(types: [.png, .webP, .image]) { urls in
                        guard let url = urls?.first else { return }
                        model.addImage3D(url: url); close()
                    }
                }
            }
            .sheet(isPresented: $pickingImage3D) {
                ShellMediaPicker(selectionLimit: 1, filter: .images) { items in
                    pickingImage3D = false
                    if let (url, _) = items.first { model.addImage3D(url: url); close() }
                }
            }
        }
    }

    private var cells: [ObjectCell] {
        [
                ObjectCell(label: AureaText.t("model_library_3d"), tag: "add.model3d.library", glyph: CupertinoGlyph.Cube,
                           tint: AureaColors.accent) { library = true },
                ObjectCell(label: AureaText.t("shape3d_title"), tag: "add.model3d.shapes", icon: AnyView(Shape3DGlyph(kind: 0))) { shapes = true },
                // 1.1.5: Terreno 3D — paisagem gerada (montanhas no começo); o painel abre na aba Forma. Par do Android.
                ObjectCell(label: AureaText.t("terrain_add"), tag: "add.model3d.terrain", icon: AnyView(TerrainGlyph())) {
                    close()
                    TerrainModel.shared.add(model, preset: 0)
                },
                ObjectCell(label: AureaText.t("sh_add_model_3d"), tag: "add.model3d.file", glyph: CupertinoGlyph.Cube, tint: AureaColors.accent) {
                    omegaRequestPicker(model, shell, .model)
                },
                ObjectCell(label: AureaText.t("sh_add_text_3d"), tag: "add.model3d.text", glyph: ShellGlyph.TextformatAlt, tint: ShellColors.text3D,
                           locked: Text3DGate.locked()) {
                    _ = model.addText3D(content: AureaText.t("panel_texto"), depth: 0.25); close()
                },
                ObjectCell(label: AureaText.t("t3d_helix_add"), tag: "add.model3d.helicalText",
                           glyph: ShellGlyph.TextformatAlt, tint: ShellColors.text3D, locked: Text3DGate.locked()) {
                    _ = model.addText3D(content: AureaText.t("panel_texto"), depth: 0.25, helical: true)
                    close()
                },
                // 0.4.1: Reflective Floor — o chão polido que espelha tudo o que é 3D, num toque. Par do Android.
                // PNG para 3D: o alfa da imagem vira a silhueta do objeto. Par do Android.
                ObjectCell(label: AureaText.t("image3d_add"), tag: "add.model3d.image", glyph: CupertinoGlyph.Photo, tint: ShellColors.text3D) {
                    choosingImage3D = true
                },
                ObjectCell(label: AureaText.t("scene_floor_reflective"), tag: "add.model3d.reflectiveFloor", glyph: CupertinoGlyph.Sparkles, tint: ShellColors.text3D) {
                    close(); model.addReflectiveFloor()
                },
                ObjectCell(label: AureaText.t("scene_workspace"), tag: "add.model3d.scene", glyph: CupertinoGlyph.Cube) { close(); model.enterSceneEditor() },
                ObjectCell(label: AureaText.t("panel_camera_3d"), tag: "add.model3d.camera", glyph: CupertinoGlyph.CameraFill) { model.addCamera(); close() },
                ObjectCell(label: AureaText.t("real_camera_title"), tag: "add.model3d.realCamera", glyph: CupertinoGlyph.CameraViewfinder) { model.startRealCamera(); close() },
                ObjectCell(label: AureaText.t("sh_add_null_3d"), tag: "add.model3d.null", icon: AnyView(ShellNullGlyph())) { model.addNull(threeD: true); close() },
                ObjectCell(label: AureaText.t("shape3d_cloud"), tag: "add.model3d.cloud",
                           icon: AnyView(Shape3DGlyph(kind: Shape3DState.cloud))) { model.addShape3D(kind: Shape3DState.cloud); close() },
        ]
    }
}

private struct VectorGridView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    let close: () -> Void
    var body: some View {
        ObjectGridView(cells: [
            ObjectCell(label: AureaText.t("editor_desenhar_pontos"), tag: "add.vector.points", icon: AnyView(ShellVectorGlyph(kind: 0))) { model.addVector(0) },
            ObjectCell(label: AureaText.t("editor_retangulo"), tag: "add.vector.rect", icon: AnyView(ShellVectorGlyph(kind: 1))) { model.addVector(1) },
            ObjectCell(label: AureaText.t("editor_elipse"), tag: "add.vector.ellipse", icon: AnyView(ShellVectorGlyph(kind: 2))) { model.addVector(2) },
            ObjectCell(label: AureaText.t("editor_poligono"), tag: "add.vector.polygon", icon: AnyView(ShellVectorGlyph(kind: 3))) { model.addVector(3) },
            ObjectCell(label: AureaText.t("editor_estrela"), tag: "add.vector.star", icon: AnyView(ShellVectorGlyph(kind: 4))) { model.addVector(4) },
            ObjectCell(label: AureaText.t("editor_importar_svg"), tag: "add.vector.svg", glyph: CupertinoGlyph.DocText) { omegaRequestPicker(model, shell, .svg) },
            ObjectCell(label: AureaText.t("psd_import"), tag: "add.vector.psd", glyph: CupertinoGlyph.PhotoOnRectangle) { omegaRequestPicker(model, shell, .psd) },
        ], footer: AureaText.t("editor_vetor_contorno_pontos_voce_arrasta_curva"))
    }
}

// MARK: - Presets como faixa de modelos (P0-6)

/// Atalhos para o navegador e a comunidade, seguidos dos presets com prévia.
private struct TextPresetStripView: View {
    @EnvironmentObject private var model: AureaModel
    let close: () -> Void
    @State private var entries: [PanelPresetEntry] = []
    @State private var discoverSeen = OmegaAddPrefs.bool("presets.discover.seen")
    @State private var discover = false

    var body: some View {
        GeometryReader { geometry in
            let layout = AddStripLayout(height: geometry.size.height)
            let cell = layout.cell
            ScrollView(.horizontal, showsIndicators: false) {
                LazyHGrid(rows: layout.rows, spacing: 0) {
                    StripActionCell(cell: cell, label: AureaText.t("om_add_view_all"), glyph: CupertinoGlyph.SquareGrid2x2, tag: "add.presets.viewAll") {
                        model.omegaPresetsBrowser = true
                    }
                    StripActionCell(cell: cell, label: AureaText.t("om_add_discover_presets"), glyph: CupertinoGlyph.Sparkles, tag: "add.presets.discover",
                                    badge: discoverSeen ? nil : AureaText.t("om_badge_new")) {
                        if !discoverSeen { discoverSeen = true; OmegaAddPrefs.set(true, "presets.discover.seen") }
                        discover = true
                    }
                    ForEach(entries) { entry in
                        Button { add(entry) } label: {
                            ZStack(alignment: .bottom) {
                                AureaColors.addPanelDeep
                                // A animação de verdade (quadros do motor); sem eles (presets salvos), o desenho de antes.
                                if let id = entry.textPreset, TextPresetPreviewArchive.has(id) {
                                    TextPresetPreview(preset: id).padding(.bottom, 16)
                                } else {
                                    PresetMotionThumb(preset: entry.textPreset).padding(.bottom, 16)
                                }
                                TitleStrip(title: entry.name)
                            }
                            .frame(width: AddStripLayout.cardSize(cell), height: AddStripLayout.cardSize(cell))
                            .clipShape(RoundedRectangle(cornerRadius: 10))
                            .frame(width: cell, height: cell).contentShape(Rectangle())
                        }
                        .buttonStyle(AureaPressStyle())
                        .accessibilityLabel(AureaText.t("tp_add_named", entry.name))
                        .accessibilityIdentifier("add.presets.item.\(entry.id)")
                    }
                }
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("add.presets.strip")
        .onAppear(perform: load)
        .fullScreenCover(isPresented: $discover) {
            VStack(spacing: 0) {
                BrowserTopBar(title: AureaText.t("om_add_discover_presets"), glyph: CupertinoGlyph.Xmark,
                              description: AureaText.t("editor_fechar"), tag: "add.presets.discover.close") { discover = false }
                HomeCommunityPresets()
            }
            .background(AureaColors.lightBackground.ignoresSafeArea())
            .environmentObject(model)
        }
    }

    private func load() {
        let all = PanelPresetEntry.loadAll().filter { $0.kind == .text && $0.fitsText(threeD: false) }
        let recents = UserDefaults.standard.stringArray(forKey: "presetRecents") ?? []
        let recent = recents.compactMap { key in all.first { $0.id == key } }
        entries = recent + all.filter { entry in !recent.contains { $0.id == entry.id } }
    }

    /// O mesmo caminho do `TextPresetPicker`: cria o texto e aplica o preset.
    private func add(_ entry: PanelPresetEntry) {
        if model.status.playing != 0 { model.playPause() }
        let id = model.addText(openEditor: false)
        guard id >= 0 else { return }
        if let native = entry.textPreset {
            guard model.engine.applyTextPreset(id, preset: native) else {
                model.toast = AureaText.t("msg_animacao_de_texto_so_vale_para"); model.refreshModel(force: true); close(); return
            }
        } else {
            guard let source = entry.source else { model.toast = AureaText.t("msg_arquivo_do_preset_nao_encontrado"); close(); return }
            let error = model.engine.applyPreset(id, json: source, duration: 0)
            if !error.isEmpty { model.toast = AureaText.t("msg_preset_nao_aplicado", AureaEngineText.reason(error)); model.refreshModel(force: true); close(); return }
        }
        var recents = UserDefaults.standard.stringArray(forKey: "presetRecents") ?? []
        recents.removeAll { $0 == entry.id }; recents.insert(entry.id, at: 0)
        UserDefaults.standard.set(Array(recents.prefix(10)), forKey: "presetRecents")
        model.refreshModel(force: true)
        model.toast = AureaText.t("msg_aplicado", entry.name)
        close()
        model.playPause()
    }
}

/// "Aa" animado pelo tipo do preset (a mesma ideia da prévia do seletor).
private struct PresetMotionThumb: View {
    let preset: UInt32?
    var body: some View {
        SwiftUI.TimelineView(.animation) { context in
            let phase = CGFloat(context.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 2.4) / 2.4)
            HStack(spacing: 0) {
                ForEach(Array("Aa".enumerated()), id: \.offset) { index, glyph in
                    let progress = min(1, max(0, min(2, phase * 2) - CGFloat(index) * 0.12))
                    let opacity: CGFloat = {
                        switch preset {
                        case .some(20), .some(21), .some(23), .some(24): return min(1, max(0, progress * 3)) * min(1, max(0, (1 - phase) * 5))
                        case .some(22): return 0.3 + 0.7 * abs(sin(phase * 60 + CGFloat(index) * 4))
                        case .none: return 1
                        default: return min(1, max(0.35, progress * 2))
                        }
                    }()
                    let scale: CGFloat = preset == 19 ? 1 - 0.8 * sin(progress * .pi) : 1
                    let lift: CGFloat = preset == 2 || preset == 9 ? (1 - progress) * 8 : 0
                    Text(String(glyph)).font(.aurea(size: 22, weight: .bold)).foregroundStyle(AureaColors.text)
                        .opacity(opacity).scaleEffect(scale).offset(y: lift)
                }
            }
        }
        .accessibilityHidden(true)
    }
}

/// "Ver tudo" dos presets: o seletor completo de hoje (Texto | Texto 3D), em tela cheia.
struct PresetsBrowserView: View {
    @EnvironmentObject private var model: AureaModel
    var body: some View {
        VStack(spacing: 0) {
            BrowserTopBar(title: AureaText.t("tp_title"), glyph: CupertinoGlyph.Xmark, description: AureaText.t("editor_fechar"),
                          tag: "presets.browser.close") { model.omegaPresetsBrowser = false }
            TextPresetPicker {
                model.omegaPresetsBrowser = false
                model.showAddLayer = false
            }
            .padding(.top, 6)
        }
        .background(AureaColors.addPanel.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("presets.browser")
    }
}

// MARK: - Barra rolável de adicionar

/// Ícones da barra: os do AUREA (fonte CupertinoIcons) e, onde a fonte
/// não tem o desenho, três desenhados (Forma: quadrado com nós; Elemento: flor;
/// Desenho: imagem com lápis), com a geometria do Android (caixa de 24, traço 2 + bold).
struct AddBarIcon: View {
    let category: Int
    let size: CGFloat
    var color: Color = AureaColors.text

    /// Visual do AUREA: os três desenhos próprios, encorpados como os outros.
    private var own: BoldGlyph? {
        guard AureaSkin.on else { return nil }
        switch category {
        case 0: return .frameShape
        case 4: return .flower
        case 6: return .editDrawing
        default: return nil
        }
    }

    var body: some View {
        if let own { BoldIcon(glyph: own, size: size, tint: color) } else { drawn }
    }

    @ViewBuilder private var drawn: some View {
        switch category {
        case 0, 4, 6:
            Canvas { context, box in AddBarDrawing.draw(category, context, box, color) }
                .frame(width: size, height: size)
                .accessibilityHidden(true)
        case 1:
            CupertinoGlyph.text(CupertinoGlyph.Photo, size: size, color: color).frame(width: size, height: size)
        default:
            CupertinoGlyph.text(ShellAddCategories.all[category].1, size: size, color: color).frame(width: size, height: size)
        }
    }
}

/// O ícone de um botão da barra pelo id (a barra e Ajustes › Personalizar o app).
struct AddBarIdIcon: View {
    let id: String
    let size: CGFloat
    var color: Color = AureaColors.text

    var body: some View {
        switch id {
        case "Captions": CupertinoGlyph.text(CupertinoGlyph.CaptionsBubble, size: size, color: color).frame(width: size, height: size)
        case ShellAddCategories.camera: CupertinoGlyph.text(CupertinoGlyph.CameraFill, size: size, color: color).frame(width: size, height: size)
        case ShellAddCategories.mockups: CupertinoGlyph.text(CupertinoGlyph.SquareGrid2x2, size: size, color: color).frame(width: size, height: size)
        case ShellAddCategories.null:
            if AureaSkin.on { AddBarNullIcon(size: size, tint: color) } else { ShellNullGlyph().frame(width: size, height: size) }
        default:
            if let index = ShellAddCategories.index(named: id) { AddBarIcon(category: index, size: size, color: color) }
        }
    }
}

/// O quadrado do nulo aberto no canto da bolinha, com a diagonal até ela. Par do `AddBarNullIcon` do Android.
struct AddBarNullIcon: View {
    let size: CGFloat
    let tint: Color
    @Environment(\.boldBall) private var pickedBall

    var body: some View {
        Canvas { context, box in
            let u = min(box.width, box.height) / 24
            func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x * u, y: y * u) }
            var square = Path()
            square.move(to: p(12.4, 4.5)); square.addLine(to: p(7.5, 4.5))
            square.addQuadCurve(to: p(4.5, 7.5), control: p(4.5, 4.5)); square.addLine(to: p(4.5, 16.5))
            square.addQuadCurve(to: p(7.5, 19.5), control: p(4.5, 19.5)); square.addLine(to: p(16.5, 19.5))
            square.addQuadCurve(to: p(19.5, 16.5), control: p(19.5, 19.5)); square.addLine(to: p(19.5, 11.6))
            let style = StrokeStyle(lineWidth: 2.2 * u, lineCap: .round, lineJoin: .round)
            context.stroke(square, with: .color(tint), style: style)
            var diagonal = Path(); diagonal.move(to: p(8.6, 15.4)); diagonal.addLine(to: p(14, 10))
            context.stroke(diagonal, with: .color(tint), style: style)
            context.fill(Path(ellipseIn: CGRect(x: 15 * u, y: 3 * u, width: 6 * u, height: 6 * u)),
                         with: .color(pickedBall ?? BoldIconData.ballColor(tint) ?? tint))
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

private enum AddBarDrawing {
    /// 0.3.4: o traço fino do estilo dos ícones (`AureaIconStyle.line`), o mesmo peso
    /// dos glifos da fonte ao lado. Par do `ADD_BAR_STROKE` do Android.
    static let stroke: CGFloat = AureaIconStyle.line

    static func draw(_ category: Int, _ context: GraphicsContext, _ box: CGSize, _ color: Color) {
        let u = min(box.width, box.height) / 24
        let o = CGPoint(x: (box.width - 24 * u) / 2, y: (box.height - 24 * u) / 2)
        func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: o.x + x * u, y: o.y + y * u) }
        let style = StrokeStyle(lineWidth: stroke * u, lineCap: .round, lineJoin: .round)
        var path = Path()
        switch category {
        case 0:
            // Forma: quadrado com um nó em cada canto.
            let lo: CGFloat = 5, hi: CGFloat = 19, r: CGFloat = 2.3
            for corner in [p(lo, lo), p(hi, lo), p(hi, hi), p(lo, hi)] {
                path.addEllipse(in: CGRect(x: corner.x - r * u, y: corner.y - r * u, width: 2 * r * u, height: 2 * r * u))
            }
            path.move(to: p(lo + r, lo)); path.addLine(to: p(hi - r, lo))
            path.move(to: p(hi, lo + r)); path.addLine(to: p(hi, hi - r))
            path.move(to: p(lo + r, hi)); path.addLine(to: p(hi - r, hi))
            path.move(to: p(lo, lo + r)); path.addLine(to: p(lo, hi - r))
            context.stroke(path, with: .color(color), style: style)
        case 4:
            // Elemento: flor de 8 pétalas (só o arco de fora de cada uma) e o miolo.
            let center = p(12, 12)
            let ring: CGFloat = 5.4 * u
            let petal: CGFloat = 3.1 * u
            let half: CGFloat = 64.3 * CGFloat.pi / 180
            for k in 0..<8 {
                let a = CGFloat(k) * CGFloat.pi / 4
                let px = center.x + ring * cos(a)
                let py = center.y + ring * sin(a)
                for t in 0...16 {
                    let b = a - half + 2 * half * CGFloat(t) / 16
                    let q = CGPoint(x: px + petal * cos(b), y: py + petal * sin(b))
                    if t == 0 { path.move(to: q) } else { path.addLine(to: q) }
                }
            }
            context.stroke(path, with: .color(color), style: style)
            let core: CGFloat = 2.1 * u
            context.stroke(Path(ellipseIn: CGRect(x: center.x - core, y: center.y - core, width: 2 * core, height: 2 * core)),
                           with: .color(color), lineWidth: stroke * u)
        default:
            // Desenho: moldura de imagem aberta no canto, montanha, sol e um lápis na diagonal.
            path.move(to: p(18, 10)); path.addLine(to: p(18, 6)); path.addQuadCurve(to: p(15, 3), control: p(18, 3))
            path.addLine(to: p(6, 3)); path.addQuadCurve(to: p(3, 6), control: p(3, 3))
            path.addLine(to: p(3, 15)); path.addQuadCurve(to: p(6, 18), control: p(3, 18)); path.addLine(to: p(10, 18))
            path.move(to: p(3.5, 15)); path.addLine(to: p(8, 10.5)); path.addLine(to: p(11.5, 14))
            path.move(to: p(11.2, 20.8)); path.addLine(to: p(14.45, 20.09)); path.addLine(to: p(21.87, 12.67))
            path.addLine(to: p(19.33, 10.13)); path.addLine(to: p(11.91, 17.55)); path.closeSubpath()
            context.stroke(path, with: .color(color), style: style)
            let sun: CGFloat = 1.5 * u
            let sunCenter = p(13, 7.5)
            context.stroke(Path(ellipseIn: CGRect(x: sunCenter.x - sun, y: sunCenter.y - sun, width: 2 * sun, height: 2 * sun)),
                           with: .color(color), lineWidth: stroke * u)
        }
    }
}

/// Faixa de categorias com os mesmos atalhos e identificadores do Android.
@MainActor struct AddBarView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    /// 1.1.5: ordem, escondidos, tamanho e nomes (Ajustes › Personalizar o app).
    @ObservedObject private var custom = AppCustomizationStore.shared

    private var iconSize: CGFloat { 23 * custom.value.buttonSize.scale }

    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 0) {
                // O padrão é `ShellAddCategories.order`, Câmera 3D, Nulo e Legendas.
                ForEach(custom.value.addBar.visible, id: \.self) { id in
                    if let key = ShellAddCategories.label(named: id) { item(id, key) }
                }
            }
            .padding(.horizontal, 4)
            .frame(maxHeight: .infinity)
        }
        .accessibilityIdentifier("addBar.scroll")
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(AureaSkin.on ? AureaSkin.panel : AureaColors.surface, in: Capsule())
        .clipShape(Capsule())
        .overlay { if !AureaSkin.on { Capsule().strokeBorder(Color.white.opacity(0.12)).allowsHitTesting(false) } }
        .padding(AureaSkin.on ? 0 : 6)
        .background(AureaSkin.on ? Color.clear : AureaColors.background, in: RoundedRectangle(cornerRadius: 26, style: .continuous))
        .padding(.horizontal, AureaSkin.on ? 8 : 10)
        .padding(.vertical, AureaSkin.on ? 6 : 4)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background((AureaSkin.on ? AureaColors.editorCanvas : AureaColors.editorBar).ignoresSafeArea(edges: .bottom))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("editor.addBar")
    }

    private func item(_ id: String, _ key: String) -> some View {
        let index = ShellAddCategories.index(named: id)
        let shown = shell.addCategory
        let active = model.showAddLayer && index != nil
            && (shown == index || (index == 4 && ShellAddCategories.inElement.contains(shown)))
        let idle = id == "Captions" && !AureaSkin.on ? AureaColors.accent : AureaColors.text
        let color: Color = active ? (AureaSkin.on ? Color.white : AureaColors.accent) : idle
        return button(AureaText.t(key), id: "addBar.\(id)", active: active, color: color, action: { tap(id, index) }) {
            AddBarIdIcon(id: id, size: iconSize, color: color)
        }
    }

    private func tap(_ id: String, _ index: Int?) {
        if let index { open(index); return }
        if id == "Captions" { model.openPanel(.captions); return }
        if id == ShellAddCategories.mockups { model.showAddLayer = false; model.mockupsBrowser = true; return }
        // Câmera 3D e Nulo: a camada nasce na hora, sem folha.
        model.openAddLayer()
        model.showAddLayer = false
        if id == ShellAddCategories.camera { model.addCamera() } else { model.addNull(threeD: false) }
    }

    private func button<Icon: View>(_ label: String, id: String, active: Bool, color: Color,
                                    action: @escaping () -> Void, @ViewBuilder icon: () -> Icon) -> some View {
        Button(action: action) {
            VStack(spacing: 2) {
                icon().accessibilityHidden(true).environment(\.boldBall, active && AureaSkin.on ? Color.white : nil)
                if custom.value.showLabels {
                    Text(label).font(.aurea(size: 10, weight: .medium))
                        .foregroundColor(color).lineLimit(1)
                }
                // O aberto no visual do Aurea: branco com a bolinha embaixo, sem fundo.
                if AureaSkin.on { MinDot(on: active).padding(.top, 1) }
            }
            .padding(.horizontal, AureaSkin.on ? 5 : 9)
            .frame(minWidth: AureaSkin.on ? 48 : StageDim.addBarItemMin, maxHeight: .infinity)
            .background(active && !AureaSkin.on ? AureaColors.accent.opacity(0.22) : Color.clear, in: Capsule())
            .contentShape(Rectangle())
        }
        .padding(.vertical, AureaSkin.on ? 4 : 2)
        .buttonStyle(.plain)
        .accessibilityLabel(label)
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityIdentifier(id)
    }

    private func open(_ index: Int) {
        if index == 3 || index == 6 {
            model.openAddLayer()
            model.showAddLayer = false
            if index == 3 { _ = model.addText() }
            else { model.addVector(0, freehand: true) }
            return
        }
        if model.showAddLayer && shell.addCategory == index {
            model.showAddLayer = false
            return
        }
        shell.addCategory = index
        model.openAddLayer()
    }
}

/// Tocar no palco enquanto uma categoria está aberta fecha a gaveta.
@MainActor struct DockVeil: View {
    @EnvironmentObject private var model: AureaModel
    let height: CGFloat

    var body: some View {
        if model.sheetContent == .adding {
            Color.black.opacity(0.45).contentShape(Rectangle())
                .frame(height: height)
                .onTapGesture { model.showAddLayer = false }
                .accessibilityHidden(true)
                .accessibilityIdentifier("editor.dock.veil")
        }
    }
}

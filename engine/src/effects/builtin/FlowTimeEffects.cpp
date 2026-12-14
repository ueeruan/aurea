// =============================================================================
//  Tempo por vetores de movimento (1.2.0): Retime óptico e Motion Blur por
//  vetores.
//
//  Pedido do dono (14/12/2026): trocar o Flow Retime e o Flow Motion Blur
//  (0.1.8–1.1.x) por efeitos com OS MESMOS CONTROLES dos plugins de retime por
//  vetores e de desfoque por vetores que ele usa. A especificação é a dos
//  manuais e da lista de controles (clean-room, ver
//  docs/architecture/VECTOR_BLUR_OPTICAL_RETIME.md); nada de código, shader
//  ou modelo dos plugins. A busca acha "twixtor" e "rsmb" pelas palavras-chave.
//
//  Os dois são DECLARATIVOS (como o Remapear tempo): não desenham na cadeia
//  de pixels. O renderer lê os parâmetros onde escolhe os quadros da fonte
//  (`video_flow_fx` em Renderer.cpp) e usa o optical flow do motor (DIS +
//  refinamento, nos dois sentidos, com a oclusão tratada). Vale na prévia e
//  no export; o som da camada não muda (como nos plugins).
//
//  Os índices de parâmetro ficam fixos nos projetos salvos. Os efeitos antigos
//  viram estes ao abrir o projeto (FlowTimeMigrate.cpp).
// =============================================================================
#include "BuiltinEffects.hpp"

namespace aurea::builtin {
namespace {

// Câmera lenta (ou rápida) com quadros criados pelos vetores de movimento.
// Velocidade: anda DENTRO da camada desde a entrada (a barra não muda de
// tamanho); 50% mostra metade da fonte no mesmo tempo. Número do quadro: o
// quadro da fonte pedido diretamente (fracionário = interpolado).
class OpticalRetime final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kOpticalRetime, "Retime óptico", "Tempo", EffectClass::Temporal};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const display[] = {"Saída com retime", "Fonte"};
        static const char* const remap[] = {"Velocidade", "Número do quadro"};
        // Os níveis de rastreio: sem vetores (mistura/mais próximo puro),
        // Rascunho e Médio a 1/4 da resolução, Alto a 1/2, Melhor inteiro
        // (no Aurea: a base da pirâmide do fluxo cresce), Neural = a rede.
        static const char* const tracking[] = {"Sem vetores", "Rascunho", "Médio", "Alto", "Melhor", "Neural (IA)"};
        static const char* const interp[] = {"Mais próximo", "Mistura", "Mistura ponderada pelo movimento"};
        static const char* const warping[] = {"Inverso", "Direto"};
        static const char* const prep[] = {"Nenhum", "Realçar contraste/borda", "Realçar gama (fonte linear)"};
        static const char* const marks[] = {"Corte A", "Corte B", "Corte C", "Sem vetores: mais próximo", "Sem vetores: mistura"};
        p.add_enum("display", "Exibir", display, 2, 0);                                        // 0
        const u32 mode = p.add_enum("time_remap_mode", "Modo de remapear tempo", remap, 2, 0); // 1
        const u32 speed = p.add_float("speed", "Velocidade", 50.0f, -1000.0f, 1000.0f,         // 2
                                      kParamAnimatable | kParamPercent, "%");
        p.typed_range(-10000.0f, 10000.0f);
        p.set_enabled_by(speed, mode, 1u);
        p.set_tip(speed, "50% = metade da velocidade (duas vezes mais longo); 200% = o dobro. Negativo volta no tempo a partir de onde está.");
        const u32 frame = p.add_float("frame", "Número do quadro", 0.0f, 0.0f, 10000.0f, kParamAnimatable); // 3
        p.typed_range(0.0f, 1000000.0f);
        p.set_enabled_by(frame, mode, 2u);
        p.set_tip(frame, "O quadro da fonte mostrado agora (fração = quadro criado entre dois). Anime de 0 no começo até o último quadro no fim.");
        const u32 track = p.add_enum("tracking", "Qualidade do rastreio", tracking, 6, 4);     // 4
        p.set_tip(track, "Sem vetores: mistura ou repete quadros. Rascunho e Médio: rápidos, para montar a animação. Alto e Melhor: vetores mais finos. Neural (IA): a rede de IA monta o quadro na exportação e na prévia parada; durante a reprodução a prévia usa os vetores da GPU.");
        p.add_enum("frame_interp", "Interpolação de quadros", interp, 3, 1);                  // 5
        const u32 warp = p.add_enum("warping", "Deformação", warping, 2, 0);                  // 6
        p.set_tip(warp, "Inverso: mais rápido. Direto: menos fantasma em câmera muito lenta, com a mistura inteligente sempre ligada.");
        const u32 smart = p.add_bool("smart_blend", "Mistura inteligente", false, kParamNone); // 7
        p.set_tip(smart, "Para panorâmica e zoom: o que entra ou sai pela borda do quadro não estica.");
        const u32 sens = p.add_float("motion_sensitivity", "Sensibilidade ao movimento", 70.0f, 0.0f, 100.0f, kParamAnimatable); // 8
        p.set_tip(sens, "Quanto um pixel pode se mover. Mais baixo: objetos que se grudam viram mistura comum. Mais alto: segue movimentos grandes.");
        p.add_enum("image_prep", "Preparo da imagem", prep, 3, 0);                             // 9
        const u32 rgba = p.add_bool("track_rgba", "Rastrear RGB+A", false, kParamNone);        // 10
        p.set_tip(rgba, "O alfa entra no rastreio: melhor em recortes, chroma key e CG com máscara.");
        const u32 comp = p.add_float("motion_blur_comp", "Compensar desfoque de movimento", 0.0f, 0.0f, 1.0f, kParamAnimatable); // 11
        p.typed_range(0.0f, 4.0f);
        p.set_tip(comp, "Ao acelerar, acrescenta o desfoque de um obturador (0,5 = 180°); ao desacelerar, tira. 0 = desligado.");
        const u32 mark = p.add_enum("mark_segments", "Fonte: marcar trechos", marks, 5, 0);   // 12
        p.set_tip(mark, "Anime com Exibir › Fonte: quadros de cortes diferentes nunca se misturam; os modos \"Sem vetores\" valem para trechos como uma fusão.");
        const u32 fps = p.add_float("input_fps", "Quadros por segundo da entrada", 0.0f, 0.0f, 240.0f, kParamNone); // 13
        p.typed_range(0.0f, 1000.0f);
        p.set_tip(fps, "0 = a taxa do próprio clipe. Com outro valor, o Número do quadro conta quadros nessa taxa.");
        // Extra do Aurea (já existia no efeito antigo): o quadro da fonte que
        // REPETE o anterior (30 dentro de 60, quadro perdido/congelado) é
        // refeito pelos vetores entre os quadros DISTINTOS em volta.
        const u32 dup = p.add_bool("replace_duplicates", "Substituir quadros duplicados", false, kParamNone); // 14
        const u32 dupSens = p.add_float("duplicate_sensitivity", "Sensibilidade", 10.0f, 0.0f, 100.0f, kParamPercent, "%"); // 15
        p.set_tip(dupSens, "Mais alta: quadros só parecidos também contam como repetidos.");
        p.add_section("tracking", "Rastreio", {track, sens, 9u, rgba});
        p.add_section("interpolation", "Quadro criado", {5u, warp, smart, comp});
        p.add_section("source", "Fonte", {mark, fps}, kInvalidIndex, false);
        p.add_section("duplicates", "Substituir quadros duplicados", {dupSens}, dup, false);
    }
    bool is_identity(const EffectEval&) const noexcept override { return true; }
};

// Desfoque de movimento calculado da própria filmagem: os vetores entre o
// quadro e o vizinho (anterior ou próximo) e cada pixel borra ao longo do
// seu movimento. Quantidade 0,5 = obturador de 180°; negativa tira desfoque.
class VectorMotionBlur final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kVectorMotionBlur, "Motion Blur por vetores", "Tempo", EffectClass::Temporal};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const display[] = {"Fonte com desfoque", "Fonte sem desfoque"};
        static const char* const track[] = {"Quadro anterior", "Próximo quadro"};
        static const char* const prep[] = {"Nenhum", "Realçar gama (fonte linear)"};
        static const char* const quality[] = {"Rascunho", "Normal", "Alta"};
        p.add_enum("display", "Exibir", display, 2, 0);                                     // 0
        const u32 tf = p.add_enum("track_frame", "Rastrear", track, 2, 0);                 // 1
        p.set_tip(tf, "De qual vizinho vem o movimento. No primeiro quadro do clipe vale sempre o próximo.");
        p.add_enum("image_prep", "Preparo da imagem", prep, 2, 0);                          // 2
        const u32 rgba = p.add_bool("track_rgba", "Rastrear RGB+A", false, kParamNone);     // 3
        p.set_tip(rgba, "O alfa entra no rastreio: melhor em recortes, chroma key e CG com máscara.");
        const u32 amount = p.add_float("blur_amount", "Quantidade de desfoque", 0.5f, 0.0f, 1.0f, kParamAnimatable); // 4
        p.typed_range(-1.0f, 4.0f);
        p.set_tip(amount, "0,5 = obturador de 180°; 1 = o movimento inteiro de um quadro. Negativo tira desfoque.");
        const u32 sens = p.add_float("sensitivity", "Sensibilidade", 70.0f, 0.0f, 100.0f, kParamAnimatable); // 5
        p.set_tip(sens, "Quanto um pixel pode se mover. Mais baixo quando o fundo pega o movimento de quem passa na frente.");
        const u32 q = p.add_enum("quality", "Qualidade dos vetores", quality, 3, 1);       // 6
        p.set_tip(q, "Rascunho: o mais leve (celular fraco, prévia). Alta: vetores mais finos.");
    }
    bool is_identity(const EffectEval&) const noexcept override { return true; }
};

} // namespace

void register_flow_time_effects(EffectRegistry& r) {
    (void)r.add(std::make_unique<OpticalRetime>());
    (void)r.add(std::make_unique<VectorMotionBlur>());
}

} // namespace aurea::builtin

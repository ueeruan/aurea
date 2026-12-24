// =============================================================================
//  Aurea / tests / AureaMotionBuild.inl  (incluído no fim de test_editor_reference.cpp)
//
//  Ferramenta, não verificação: monta pelo motor um projeto editável de motion
//  do AureaOS a partir de um plano de texto e grava o .aureaproj com a mídia e
//  as fontes dentro. Generaliza o AureaPindownBuild (imagens + exposição) com
//  formas, texto, desfoque gaussiano, recorte (máscara de recorte), pai/filho,
//  inclinação e motion blur. Sem as variáveis abaixo, não faz nada.
//
//    AUREA_MOTION_PLAN     plano (build/agents/<proj>/plan.py)
//    AUREA_MOTION_AUREA    onde gravar o .aurea montado
//    AUREA_MOTION_PACKAGE  onde gravar o .aureaproj
//    AUREA_MOTION_TITLE    título do projeto (opcional)
//    AUREA_MOTION_CHECK    pasta de conferência: o pacote é importado de novo e
//                          os quadros saem em PNG (f_00000.png…)
//    AUREA_MOTION_CHECK_ONLY=1  só a conferência de um pacote já gravado
//
//  Plano (uma linha por instrução; '_' no texto vira espaço):
//    COMP w h fps quadros r g b        SHUTTER graus (liga o motion blur da comp)
//    LAYER id image|shape|text|null nome início fim
//      PNG caminho escalaBase | SHAPE preset | SP param valor | FILL r g b a
//      TEXT fonte tamanho tracking r g b conteúdo | ALIGN 0|1|2
//      ANCH ax ay | PARENT id | CLIP | MB | STATIC prop v
//      KEY prop quadro valor L|B|H [x1 y1 x2 y2]
//    props: px py sx sy rot opa skx sky (transform), sw sh cr (forma: largura,
//    altura, canto), blur (Desfoque gaussiano, px).
//
//  3D (riot-vandal, 15/12): cena da composição — STUDIO n | HDRI caminho fundo
//  intensidade giro | ENV intensidade giro | TONEMAP op exp | BLOOM 0|1 força
//  limiar | FOG 0|1 densidade raios r g b | QUALITY n | AO 0|1 força raio |
//  FLOOR modo r g b rug refl contato fade | VFX p v | RT modo gi.
//  Camadas model|camera|light|shape3d|particles|adjust: MODEL caminho |
//  LIGHTKIND k | S3D tipo | S3DCOLOR r g b a | PART preset | ADJ chave 0|1 |
//  D3 | BLEND modo | CAM p v | LP p v | MAT m p v | POI x y z |
//  FX chave | FXP id v [v v v] | FXK id comp quadro valor L|B|H [bezier].
//  props 3D: pz rx ry rz sz sc (escala nos 3 eixos), fov foc fd ap cb
//  poix poiy poiz (câmera), li lr lg lb lcone (luz).
//  AUREA_MOTION_CHECK_STEP / _FIRST / _LAST: quais quadros conferir.
//
//  Vídeo e som (edit do Paquetá, 20/12): LAYER id video|audio … + MEDIA
//  "caminho" (import_video/import_audio; a composição mantém o tamanho e a
//  duração do plano) | REMAP quadro_da_comp quadro_da_fonte (liga o
//  remapeamento; chaves lineares) | FBLEND 0|1|2 (repetir, misturar, optical
//  flow) | VBLUR quantidade (desfoque pelo movimento do vídeo). Depois de um
//  FX aurea.color.cube_lut: LUT "arquivo.cube" (vai para dentro do pacote).
//
//  Projeto enxuto (remakes, 23/12): LAYER id seq|vector|comp …
//    SEQ "pasta" fps          sequência de imagens numa camada só
//    VPATH largura r g b fechado n + n×(x y ex ey sx sy)   caminho vetorial com
//      contorno redondo; props trim0 trim1 (aparar, %)
//    COMPOSE id id …          agrupa as camadas já criadas nesta pré-composição
//    COMPOF id                outra camada mostrando a MESMA pré-composição
//    INNER n                  quadro de dentro no começo da camada (comp)
//    ANIM props base          novo animador de texto (seletor de expressão)
//      AS chave valor | AK chave quadro valor L|B|H [bezier] | AX chave "expressão"
//      AF campo valor
//    TSTROKE largura r g b a | TALPHA a (texto) | STROKE largura r g b a (forma)
//    GRAD tipo r g b a r g b a x0 y0 x1 y1 (forma; pontas relativas à caixa)
//    TXT "conteúdo" (com espaços e quebras \\n; troca o do TEXT)
//
//  Tudo passa pela API do app (new_project, import_image, add_shape, add_text,
//  add_null, comandos); nada do formato é escrito à mão.
// =============================================================================

#include <iomanip>

#include "aurea/timeline/ShapeFill.hpp"
#include "aurea/vector/Vector.hpp"

namespace motionbuild {

namespace fs = std::filesystem;
using pindown::Key;
using pindown::load_image;
using pindown::s8;

struct FxPlan {
    std::string key;
    std::vector<std::pair<std::string, std::vector<f32>>> sets;
    std::string lut;
    std::map<std::pair<std::string, u32>, std::vector<Key>> keys;
};
/// 38..40 (quantidade da expressão) são do segundo seletor do animador.
u32 anim_key(u32 p) { return p >= 38 && p <= 40 ? p + 64 : p; }
struct AnimPlan {
    u32 props = 0, base = 0;
    std::vector<std::pair<u32, f32>> sets, fields;
    std::map<u32, std::vector<Key>> keys;
    std::vector<std::pair<u32, std::string>> exprs;
};
struct LayerPlan {
    std::string seqDir, compOf;
    f64 seqFps = 0;
    i64 inner = 0;
    std::vector<std::string> compose;
    std::vector<AnimPlan> anims;
    f32 strokeW = -1, stroke[4]{0, 0, 0, 1}, textAlpha = 1, vecW = 0, vecRgb[3]{1, 1, 1};
    bool vecClosed = false, hasGrad = false;
    std::vector<f32> vecPts, vecDash;
    std::vector<std::pair<i64, std::string>> textKeys;
    u32 gradType = 0;
    f32 grad[12]{};
    std::string id, kind, name, png, parent;
    f32 base = 1, ax = 0, ay = 0;
    bool hasAnchor = false, clip = false, mb = false;
    i64 start = 0, end = 0;
    u32 preset = 13, align = 1;
    f32 fill[4]{1, 1, 1, 1};
    bool hasFill = false;
    std::vector<std::pair<u32, f32>> shapeParams;
    std::string font, content;
    f32 size = 0, tracking = 0, rgb[3]{1, 1, 1};
    std::map<std::string, f32> statics;
    std::map<std::string, std::vector<Key>> keys;
    // 3D
    std::string model, adjKey, s3dImage;
    f32 s3dRough = -1, s3dMetal = -1;
    u32 lightKind = 1, s3dKind = 0, particlePreset = 0, blend = 0;
    bool adj3d = false, d3 = false, hasS3dColor = false, hasPoi = false, hasBlend = false;
    f32 s3dColor[4]{1, 1, 1, 1}, poi[3]{0, 0, 0};
    std::vector<std::pair<u32, f32>> camParams, lightParams;
    std::vector<std::tuple<u32, u32, f32>> matParams;
    std::vector<FxPlan> fx;
    // vídeo/som
    std::string media;
    std::vector<std::pair<i64, f32>> remap;
    i32 frameBlend = -1;
    f32 vectorBlur = -1;
};
struct Plan {
    u32 w = 0, h = 0, frames = 0;
    f64 fps = 30;
    f32 bg[4]{0, 0, 0, 1};
    f32 shutter = -1;
    std::vector<LayerPlan> layers;
    std::vector<std::string> scene;
};

/// Vídeo no host (sem decoder da plataforma): os quadros NV12 que o FFmpeg
/// extraiu (`ffmpeg -i x.mp4 -pix_fmt nv12 -f rawvideo x.mp4.nv12`, com
/// "largura altura quadros fps" em x.mp4.nv12.txt) na pasta AUREA_MOTION_NV12_DIR,
/// achados pelo nome do arquivo. Cor do bruto: BT.709, faixa limitada. WAV vai
/// para a sonda de sempre.
class Nv12Frame final : public DecodedFrame {
public:
    std::vector<u8> data;
    bool owns_cpu_backing() const noexcept override { return !data.empty(); }
};

struct Nv12Clip {
    std::string path;
    u32 w = 0, h = 0, frames = 0;
    f64 fps = 30;
};

bool nv12_clip(const char* source, Nv12Clip& clip) {
    const char* dir = std::getenv("AUREA_MOTION_NV12_DIR");
    if (!dir || !*dir || !source) return false;
    const std::string name = s8(fs::u8path(source).filename());
    clip.path = s8(fs::u8path(dir) / fs::u8path(name + ".nv12"));
    std::ifstream meta(fs::u8path(clip.path + ".txt"));
    return meta && (meta >> clip.w >> clip.h >> clip.frames >> clip.fps) && clip.w && clip.h && clip.frames;
}

class Nv12Decoder final : public VideoDecoderBackend {
public:
    explicit Nv12Decoder(const Nv12Clip& c) : clip_(c), file_(fs::u8path(c.path), std::ios::binary) {
        info_.codedWidth = c.w;
        info_.codedHeight = c.h;
        info_.fps = c.fps;
        info_.durationUs = static_cast<i64>(std::llround(c.frames * 1e6 / c.fps));
        info_.color.matrix = YCbCrMatrix::BT709;
        info_.color.fullRange = false;
        info_.color.primaries = ColorPrimaries::BT709;
        info_.color.transfer = TransferFunction::SRGB;
        info_.color.fromStream = true;
        std::snprintf(info_.codec, sizeof(info_.codec), "%s", "video/avc");
        std::snprintf(info_.decoderName, sizeof(info_.decoderName), "%s", "nv12-host");
    }
    const VideoStreamInfo& info() const noexcept override { return info_; }
    Status seek_to_keyframe(i64 targetUs) noexcept override {
        const f64 f = static_cast<f64>(targetUs) * clip_.fps / 1e6 + 0.5;
        pos_ = std::min<u32>(f <= 0 ? 0u : static_cast<u32>(f), clip_.frames - 1);
        return OkStatus;
    }
    Status next_frame(i64 deliverFromUs, FrameRef& out, i64& outPtsUs, bool& eos) noexcept override {
        eos = false;
        if (pos_ >= clip_.frames) { eos = true; outPtsUs = pts(clip_.frames - 1); return OkStatus; }
        const u32 index = pos_++;
        outPtsUs = pts(index);
        eos = pos_ >= clip_.frames;
        if (outPtsUs < deliverFromUs) return OkStatus;
        const usize ySize = static_cast<usize>(clip_.w) * clip_.h;
        const usize uvSize = static_cast<usize>((clip_.w + 1) / 2) * ((clip_.h + 1) / 2) * 2;
        auto* f = new Nv12Frame();
        f->data.resize(ySize + uvSize);
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(index) * static_cast<std::streamoff>(ySize + uvSize));
        file_.read(reinterpret_cast<char*>(f->data.data()), static_cast<std::streamsize>(f->data.size()));
        f->ptsUs = outPtsUs;
        f->width = clip_.w; f->height = clip_.h; f->visibleWidth = clip_.w; f->visibleHeight = clip_.h;
        f->format = PixelFormat::NV12;
        f->bufferId = index;
        f->planes[0] = f->data.data();
        f->planes[1] = f->data.data() + ySize;
        f->strides[0] = clip_.w;
        f->strides[1] = ((clip_.w + 1) / 2) * 2;
        f->planeCount = 2;
        out = FrameRef::adopt(f);
        return OkStatus;
    }
    u32 max_live_frames() const noexcept override { return 16; }
    i64 keyframe_interval_us() const noexcept override { return static_cast<i64>(std::llround(1e6 / clip_.fps)); }

private:
    i64 pts(u32 i) const { return static_cast<i64>(std::llround(i * 1e6 / clip_.fps)); }
    Nv12Clip clip_;
    std::ifstream file_;
    VideoStreamInfo info_{};
    u32 pos_ = 0;
};

class HostMedia final : public VideoSourceFactory {
public:
    bool probe(const char* path, MediaProbe& out) override {
        Nv12Clip c;
        if (!nv12_clip(path, c)) return wav_.probe(path, out);
        Nv12Decoder d(c);
        out.video = d.info();
        out.hasVideo = true;
        std::error_code ec;
        out.fileBytes = static_cast<u64>(fs::file_size(fs::u8path(path), ec));
        return true;
    }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& asset, MediaPriority) override {
        Nv12Clip c;
        if (!nv12_clip(asset.sourcePath.c_str(), c)) return nullptr;
        return std::make_unique<Nv12Decoder>(c);
    }

private:
    pindown::WavProbe wav_;
};

bool init_host(Engine& e, HostMedia& media) {
    EngineConfig config;
    config.backend = new vk::Backend();
    config.backendConfig.enableValidation = false;
    config.disableAutosave = true;
    config.workerCount = 2;
    config.mediaFactory = &media;
    config.imageLoader = &load_image;
    return e.initialize(config).ok();
}

std::string spaced(std::string s) { for (char& c : s) if (c == '_') c = ' '; return s; }

bool read_plan(const std::string& path, Plan& plan) {
    std::ifstream f(fs::u8path(path));
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream s(line);
        std::string tag;
        s >> tag;
        LayerPlan* l = plan.layers.empty() ? nullptr : &plan.layers.back();
        if (tag == "COMP") {
            u32 r, g, b;
            s >> plan.w >> plan.h >> plan.fps >> plan.frames >> r >> g >> b;
            plan.bg[0] = r / 255.f; plan.bg[1] = g / 255.f; plan.bg[2] = b / 255.f;
        } else if (tag == "SHUTTER") {
            s >> plan.shutter;
        } else if (tag == "STUDIO" || tag == "HDRI" || tag == "ENV" || tag == "TONEMAP" || tag == "BLOOM" ||
                   tag == "FOG" || tag == "QUALITY" || tag == "AO" || tag == "FLOOR" || tag == "VFX" || tag == "RT") {
            plan.scene.push_back(line);
        } else if (tag == "LAYER") {
            LayerPlan n;
            s >> n.id >> n.kind >> n.name >> n.start >> n.end;
            n.name = spaced(n.name);
            plan.layers.push_back(std::move(n));
        } else if (!l) {
            continue;
        } else if (tag == "PNG") {
            s >> l->png >> l->base;
        } else if (tag == "SHAPE") {
            s >> l->preset;
        } else if (tag == "SP") {
            u32 p; f32 v; s >> p >> v; l->shapeParams.emplace_back(p, v);
        } else if (tag == "FILL") {
            f32 r, g, b, a; s >> r >> g >> b >> a;
            l->fill[0] = r / 255.f; l->fill[1] = g / 255.f; l->fill[2] = b / 255.f; l->fill[3] = a / 255.f;
            l->hasFill = true;
        } else if (tag == "TEXT") {
            u32 r, g, b;
            s >> l->font >> l->size >> l->tracking >> r >> g >> b >> l->content;
            l->content = spaced(l->content);
            l->rgb[0] = r / 255.f; l->rgb[1] = g / 255.f; l->rgb[2] = b / 255.f;
        } else if (tag == "TXT") {
            s >> std::quoted(l->content);
            for (usize at; (at = l->content.find("|n")) != std::string::npos;) l->content.replace(at, 2, "\n");
        } else if (tag == "SEQ") {
            s >> std::quoted(l->seqDir) >> l->seqFps;
        } else if (tag == "VPATH") {
            u32 r, g, b, n = 0;
            s >> l->vecW >> r >> g >> b >> l->vecClosed >> n;
            l->vecRgb[0] = r / 255.f; l->vecRgb[1] = g / 255.f; l->vecRgb[2] = b / 255.f;
            for (u32 i = 0; i < n * 6; ++i) { f32 v = 0; s >> v; l->vecPts.push_back(v); }
        } else if (tag == "DASH") {
            f32 v; while (s >> v) l->vecDash.push_back(v);
        } else if (tag == "TK") {
            i64 q; std::string t; s >> q >> std::quoted(t); l->textKeys.emplace_back(q, t);
        } else if (tag == "COMPOSE") {
            std::string id;
            while (s >> id) l->compose.push_back(id);
        } else if (tag == "COMPOF") {
            s >> l->compOf;
        } else if (tag == "INNER") {
            s >> l->inner;
        } else if (tag == "TSTROKE" || tag == "STROKE") {
            s >> l->strokeW;
            for (f32& c : l->stroke) { s >> c; c /= 255.f; }
        } else if (tag == "TALPHA") {
            s >> l->textAlpha;
        } else if (tag == "GRAD") {
            s >> l->gradType;
            for (u32 i = 0; i < 12; ++i) { s >> l->grad[i]; if (i < 8) l->grad[i] /= 255.f; }
            l->hasGrad = true;
        } else if (tag == "ANIM") {
            AnimPlan a; s >> a.props >> a.base; l->anims.push_back(std::move(a));
        } else if (tag == "AS" && !l->anims.empty()) {
            u32 p; f32 v; s >> p >> v; l->anims.back().sets.emplace_back(p, v);
        } else if (tag == "AF" && !l->anims.empty()) {
            u32 p; f32 v; s >> p >> v; l->anims.back().fields.emplace_back(p, v);
        } else if (tag == "AX" && !l->anims.empty()) {
            u32 p; std::string x; s >> p >> std::quoted(x); l->anims.back().exprs.emplace_back(p, x);
        } else if (tag == "AK" && !l->anims.empty()) {
            u32 p; Key k; s >> p >> k.frame >> k.value >> k.interp;
            if (k.interp == 'B') s >> k.b[0] >> k.b[1] >> k.b[2] >> k.b[3];
            l->anims.back().keys[p].push_back(k);
        } else if (tag == "ALIGN") {
            s >> l->align;
        } else if (tag == "ANCH") {
            s >> l->ax >> l->ay; l->hasAnchor = true;
        } else if (tag == "PARENT") {
            s >> l->parent;
        } else if (tag == "CLIP") {
            l->clip = true;
        } else if (tag == "MB") {
            l->mb = true;
        } else if (tag == "STATIC") {
            std::string prop; f32 v; s >> prop >> v; l->statics[prop] = v;
        } else if (tag == "KEY") {
            std::string prop; Key k;
            s >> prop >> k.frame >> k.value >> k.interp;
            if (k.interp == 'B') s >> k.b[0] >> k.b[1] >> k.b[2] >> k.b[3];
            if (prop == "sc") {
                for (const char* p : {"sx", "sy", "sz"}) l->keys[p].push_back(k);
            } else {
                l->keys[prop].push_back(k);
            }
        } else if (tag == "MODEL") {
            s >> std::quoted(l->model);
        } else if (tag == "LIGHTKIND") {
            s >> l->lightKind;
        } else if (tag == "S3D") {
            s >> l->s3dKind;
        } else if (tag == "S3DCOLOR") {
            for (f32& c : l->s3dColor) { s >> c; c /= 255.f; }
            l->hasS3dColor = true;
        } else if (tag == "S3DIMG") {
            s >> std::quoted(l->s3dImage);
        } else if (tag == "S3DPBR") {
            s >> l->s3dRough >> l->s3dMetal;
        } else if (tag == "PART") {
            s >> l->particlePreset;
        } else if (tag == "ADJ") {
            s >> l->adjKey >> l->adj3d;
        } else if (tag == "D3") {
            l->d3 = true;
        } else if (tag == "BLEND") {
            s >> l->blend; l->hasBlend = true;
        } else if (tag == "CAM") {
            u32 p; f32 v; s >> p >> v; l->camParams.emplace_back(p, v);
        } else if (tag == "LP") {
            u32 p; f32 v; s >> p >> v; l->lightParams.emplace_back(p, v);
        } else if (tag == "MAT") {
            u32 m, p; f32 v; s >> m >> p >> v; l->matParams.emplace_back(m, p, v);
        } else if (tag == "POI") {
            s >> l->poi[0] >> l->poi[1] >> l->poi[2]; l->hasPoi = true;
        } else if (tag == "MEDIA") {
            s >> std::quoted(l->media);
        } else if (tag == "REMAP") {
            i64 at; f32 v; s >> at >> v; l->remap.emplace_back(at, v);
        } else if (tag == "FBLEND") {
            s >> l->frameBlend;
        } else if (tag == "VBLUR") {
            s >> l->vectorBlur;
        } else if (tag == "LUT" && !l->fx.empty()) {
            s >> std::quoted(l->fx.back().lut);
        } else if (tag == "FX") {
            FxPlan f; s >> f.key; l->fx.push_back(std::move(f));
        } else if (tag == "FXP" && !l->fx.empty()) {
            std::string id; s >> id;
            std::vector<f32> v; f32 x;
            while (s >> x) v.push_back(x);
            l->fx.back().sets.emplace_back(id, v);
        } else if (tag == "FXK" && !l->fx.empty()) {
            std::string id; u32 comp; Key k;
            s >> id >> comp >> k.frame >> k.value >> k.interp;
            if (k.interp == 'B') s >> k.b[0] >> k.b[1] >> k.b[2] >> k.b[3];
            l->fx.back().keys[{id, comp}].push_back(k);
        }
    }
    return plan.w && plan.h && plan.frames && !plan.layers.empty();
}

bool transform_prop(const std::string& p, TrackRef& ref) {
    if (p == "px") ref.property = TrackProperty::PositionX;
    else if (p == "py") ref.property = TrackProperty::PositionY;
    else if (p == "sx") ref.property = TrackProperty::ScaleX;
    else if (p == "sy") ref.property = TrackProperty::ScaleY;
    else if (p == "rot") ref.property = TrackProperty::RotationZ;
    else if (p == "opa") ref.property = TrackProperty::Opacity;
    else if (p == "skx") ref.property = TrackProperty::SkewX;
    else if (p == "sky") ref.property = TrackProperty::SkewY;
    else if (p == "pz") ref.property = TrackProperty::PositionZ;
    else if (p == "sz") ref.property = TrackProperty::ScaleZ;
    else if (p == "rx") ref.property = TrackProperty::RotationX;
    else if (p == "ry") ref.property = TrackProperty::RotationY;
    else if (p == "rz") ref.property = TrackProperty::RotationZ;
    else if (p == "fov") ref.property = TrackProperty::Fov;
    else if (p == "foc") ref.property = TrackProperty::FocalLength;
    else if (p == "fd") ref.property = TrackProperty::FocusDistance;
    else if (p == "ap") ref.property = TrackProperty::Aperture;
    else if (p == "cb") ref.property = TrackProperty::CameraBlur;
    else if (p == "poix") ref.property = TrackProperty::CameraPoiX;
    else if (p == "poiy") ref.property = TrackProperty::CameraPoiY;
    else if (p == "poiz") ref.property = TrackProperty::CameraPoiZ;
    else if (p == "li") ref.property = TrackProperty::LightIntensity;
    else if (p == "lr") ref.property = TrackProperty::LightColorR;
    else if (p == "lg") ref.property = TrackProperty::LightColorG;
    else if (p == "lb") ref.property = TrackProperty::LightColorB;
    else if (p == "lcone") ref.property = TrackProperty::LightConeAngle;
    else return false;
    return true;
}

u32 shape_param(const std::string& p) { return p == "sw" ? 5u : p == "sh" ? 6u : p == "cr" ? 1u : kInvalidIndex; }

bool is_3d_kind(const std::string& k) {
    return k == "model" || k == "camera" || k == "light" || k == "shape3d" || k == "particles" || k == "adjust";
}

/// Uma linha de cena (STUDIO, FOG...) na composição atual.
bool apply_scene_line(Engine& e, const std::string& line) {
    std::istringstream s(line);
    std::string tag;
    s >> tag;
    if (tag == "STUDIO") { u32 n = 0; s >> n; return e.set_studio_environment(n).ok(); }
    if (tag == "HDRI") {
        std::string path; bool bg = false; f32 in = 1, rot = 0;
        s >> std::quoted(path) >> bg >> in >> rot;
        return e.import_hdri(path.c_str(), 0, bg).ok() && e.set_environment_params(in, rot);
    }
    if (tag == "ENV") { f32 in = 1, rot = 0; s >> in >> rot; return e.set_environment_params(in, rot); }
    if (tag == "TONEMAP") { u32 op = 0; f32 ex = 1; s >> op >> ex; return e.set_scene3d_tonemap(op, ex); }
    if (tag == "BLOOM") { bool on = false; f32 a = 0, b = 0; s >> on >> a >> b; return e.set_scene3d_bloom(on, a, b); }
    if (tag == "FOG") {
        bool on = false; f32 d = 0, r = 0, c[3]{};
        s >> on >> d >> r >> c[0] >> c[1] >> c[2];
        return e.set_scene3d_fog(on, d, r, c[0], c[1], c[2]);
    }
    if (tag == "QUALITY") { u32 q = 0; s >> q; return e.set_scene3d_quality(q); }
    if (tag == "AO") { bool on = false; f32 a = 0, b = 0; s >> on >> a >> b; return e.set_scene3d_ao(on, a, b); }
    if (tag == "FLOOR") {
        u32 m = 0; f32 f[7]{};
        s >> m; for (f32& v : f) s >> v;
        return e.set_scene_floor(m, f[0], f[1], f[2], f[3], f[4], f[5], f[6]);
    }
    if (tag == "VFX") { u32 p = 0; f32 v = 0; s >> p >> v; return e.set_scene3d_vfx_setting(p, v); }
    if (tag == "RT") { u32 m = 0; f32 g = 0; s >> m >> g; return e.set_scene3d_raytracing(m, g); }
    return false;
}

} // namespace motionbuild

AUREA_TEST(MotionBuild, BuildEditableProjectPackage) {
    using namespace motionbuild;
    const char* planPath = std::getenv("AUREA_MOTION_PLAN");
    const char* aureaPath = std::getenv("AUREA_MOTION_AUREA");
    const char* packagePath = std::getenv("AUREA_MOTION_PACKAGE");
    const char* checkDir = std::getenv("AUREA_MOTION_CHECK");
    const char* titleEnv = std::getenv("AUREA_MOTION_TITLE");
    if (!planPath || !aureaPath || !packagePath || !*planPath || !*aureaPath || !*packagePath) return;
    const std::string title = titleEnv && *titleEnv ? titleEnv : "Aurea";
    Plan plan;
    AUREA_CHECK(read_plan(planPath, plan));
    if (plan.layers.empty()) return;

    HostMedia wav;
    const char* checkOnly = std::getenv("AUREA_MOTION_CHECK_ONLY");
    const bool build = !(checkOnly && *checkOnly == '1');
    if (build) {
        Engine e;
        AUREA_CHECK(init_host(e, wav));
        AUREA_CHECK(e.new_project(plan.w, plan.h, plan.fps, title.c_str(), plan.bg).ok());
        Composition* comp = pindown::current(e);
        AUREA_CHECK(comp != nullptr);
        if (!comp) return;
        Command dur;
        dur.type = CommandType::CompositionSetDuration;
        dur.comp_duration.comp = e.project()->timeline().current();
        dur.comp_duration.duration = FrameIndex{static_cast<i64>(plan.frames)};
        AUREA_CHECK(e.apply_command(dur).ok());
        if (plan.shutter >= 0) {
            AUREA_CHECK(e.set_composition_motion_blur(true));
            AUREA_CHECK(e.set_shutter_angle(plan.shutter));
        }
        for (const std::string& line : plan.scene) {
            const bool ok = apply_scene_line(e, line);
            if (!ok) std::printf("    cena: falhou '%s'\n", line.c_str());
            AUREA_CHECK(ok);
        }

        std::map<std::string, u64> ids;
        u32 keyCount = 0;
        for (const LayerPlan& lp : plan.layers) {
            u64 idv = 0;
            if (lp.kind == "text") {
                const auto font = e.import_font(lp.font.c_str());
                AUREA_CHECK(font.ok());
                if (!font.ok()) return;
                const auto id = e.add_text(lp.content.c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
                AUREA_CHECK(e.set_text_font(idv, font->family, font->weight, font->italic, font->path));
                Command c;
                c.type = CommandType::TextSetAlignment;
                c.text_align.layer = LayerId::unpack(idv);
                c.text_align.alignment = lp.align;
                AUREA_CHECK(e.apply_command(c).ok());
                c = Command{};
                c.type = CommandType::TextSetSize;
                c.text_size.layer = LayerId::unpack(idv);
                c.text_size.size = lp.size;
                AUREA_CHECK(e.apply_command(c).ok());
                c = Command{};
                c.type = CommandType::TextSetColor;
                c.text_color.layer = LayerId::unpack(idv);
                c.text_color.r = lp.rgb[0]; c.text_color.g = lp.rgb[1]; c.text_color.b = lp.rgb[2]; c.text_color.a = lp.textAlpha;
                AUREA_CHECK(e.apply_command(c).ok());
                if (lp.tracking != 0) {
                    f32 style[22]{};
                    AUREA_CHECK(e.query_text_style(idv, style, 22));
                    style[19] = lp.tracking;
                    AUREA_CHECK(e.set_text_style(idv, style, 20));
                }
                if (lp.strokeW >= 0) {
                    c = Command{};
                    c.type = CommandType::TextSetStrokeWidth;
                    c.text_stroke_width.layer = LayerId::unpack(idv); c.text_stroke_width.width = lp.strokeW;
                    AUREA_CHECK(e.apply_command(c).ok());
                    c = Command{};
                    c.type = CommandType::TextSetStrokeColor;
                    c.text_color.layer = LayerId::unpack(idv);
                    c.text_color.r = lp.stroke[0]; c.text_color.g = lp.stroke[1]; c.text_color.b = lp.stroke[2]; c.text_color.a = lp.stroke[3];
                    AUREA_CHECK(e.apply_command(c).ok());
                }
                for (const AnimPlan& ap : lp.anims) {
                    const i32 ai = e.add_text_animator(idv, ap.props | kTextPropPosition);   // só opacidade criaria uma animação pronta
                    AUREA_CHECK(ai >= 0);
                    if (ai < 0) continue;
                    AUREA_CHECK(e.set_text_animator_field(idv, static_cast<u32>(ai), 0, static_cast<f32>(ap.props)));
                    AUREA_CHECK(e.add_text_selector(idv, static_cast<u32>(ai), kTextSelectorExpression) == 1);
                    AUREA_CHECK(e.set_text_animator_field(idv, static_cast<u32>(ai), 16, 0));   // o intervalo sai; vale só a expressão
                    AUREA_CHECK(e.set_text_animator_field(idv, static_cast<u32>(ai), 36, kTextModeAdd));
                    AUREA_CHECK(e.set_text_animator_field(idv, static_cast<u32>(ai), 34, static_cast<f32>(ap.base)));
                    for (const auto& [f, v] : ap.fields) AUREA_CHECK(e.set_text_animator_field(idv, static_cast<u32>(ai), f, v));
                    for (const auto& [p, v] : ap.sets) AUREA_CHECK(e.set_text_anim_param(idv, static_cast<u32>(ai), anim_key(p), v));
                }
            } else if (lp.kind == "shape") {
                const auto id = e.add_shape(lp.preset);
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
                for (const auto& [p, v] : lp.shapeParams) {
                    Command c;
                    c.type = CommandType::ShapeSetParam;
                    c.shape_param.layer = LayerId::unpack(idv);
                    c.shape_param.param = p;
                    c.shape_param.value = v;
                    AUREA_CHECK(e.apply_command(c).ok());
                }
                if (lp.hasFill) {
                    Command c;
                    c.type = CommandType::ShapeSetFill;
                    c.text_color.layer = LayerId::unpack(idv);
                    c.text_color.r = lp.fill[0]; c.text_color.g = lp.fill[1]; c.text_color.b = lp.fill[2]; c.text_color.a = lp.fill[3];
                    AUREA_CHECK(e.apply_command(c).ok());
                }
                if (lp.strokeW >= 0) {
                    Command c;
                    c.type = CommandType::ShapeSetParam;
                    c.shape_param.layer = LayerId::unpack(idv); c.shape_param.param = 4; c.shape_param.value = lp.strokeW;
                    AUREA_CHECK(e.apply_command(c).ok());
                    c = Command{};
                    c.type = CommandType::ShapeSetStroke;
                    c.text_color.layer = LayerId::unpack(idv);
                    c.text_color.r = lp.stroke[0]; c.text_color.g = lp.stroke[1]; c.text_color.b = lp.stroke[2]; c.text_color.a = lp.stroke[3];
                    AUREA_CHECK(e.apply_command(c).ok());
                }
                if (lp.hasGrad) {
                    AUREA_CHECK(e.set_shape_fill_mode(idv, 2));
                    AUREA_CHECK(e.set_shape_gradient_type(idv, lp.gradType));
                    AUREA_CHECK(e.set_shape_fill_value(idv, shape_fill::kGroupGrad0, lp.grad, 4));
                    AUREA_CHECK(e.set_shape_fill_value(idv, shape_fill::kGroupGrad1, lp.grad + 4, 4));
                    AUREA_CHECK(e.set_shape_fill_value(idv, shape_fill::kGroupStart, lp.grad + 8, 2));
                    AUREA_CHECK(e.set_shape_fill_value(idv, shape_fill::kGroupEnd, lp.grad + 10, 2));
                }
            } else if (lp.kind == "vector") {
                const auto id = e.add_vector_layer(0);
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
                std::vector<f32> doc; std::string names;
                AUREA_CHECK(e.vector_document(idv, doc, names));
                VectorData data;
                AUREA_CHECK(vector::decode_document(doc.data(), doc.size(), names, data) && !data.groups.empty());
                if (data.groups.empty()) return;
                VectorGroup& g = data.groups[0];
                g.name = lp.name;
                g.fill.enabled = false;
                g.stroke.enabled = true;
                g.stroke.width = lp.vecW; g.stroke.cap = 1; g.stroke.join = 1;
                g.stroke.paint.color = Vec4{lp.vecRgb[0], lp.vecRgb[1], lp.vecRgb[2], 1.0f};
                g.trim.enabled = true;
                if (!lp.vecDash.empty()) { g.stroke.dashes = lp.vecDash; g.stroke.cap = 0; }
                doc.clear();
                vector::encode_document(data, doc, names);
                AUREA_CHECK(e.set_vector_document(idv, doc.data(), doc.size(), names, false));
                BezierPath path;
                path.closed = lp.vecClosed;
                for (usize i = 0; i + 6 <= lp.vecPts.size(); i += 6) {
                    BezierVertex v;
                    v.p = Vec2{lp.vecPts[i], lp.vecPts[i + 1]};
                    v.in = Vec2{lp.vecPts[i + 2], lp.vecPts[i + 3]};
                    v.out = Vec2{lp.vecPts[i + 4], lp.vecPts[i + 5]};
                    path.v.push_back(v);
                }
                std::vector<f32> bez;
                vector::encode_path(path, bez);
                AUREA_CHECK(e.set_vector_path(idv, 0, 0, bez.data(), bez.size(), false));
            } else if (lp.kind == "seq") {
                ImageSequenceImport q;
                q.paths = {lp.seqDir};
                q.fps = lp.seqFps > 0 ? lp.seqFps : plan.fps;
                q.displayName = lp.name;
                const auto id = e.import_image_sequence(q);
                if (!id.ok()) std::printf("    %s: sequência %s: %s\n", lp.id.c_str(), lp.seqDir.c_str(), std::string(id.status().message()).c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "comp" && !lp.compose.empty()) {
                std::vector<u64> in;
                for (const std::string& c : lp.compose) { AUREA_CHECK(ids.count(c) == 1); in.push_back(ids[c]); }
                const auto id = e.precompose(in.data(), static_cast<u32>(in.size()), lp.name.c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "comp") {
                Composition* c = pindown::current(e);
                AUREA_CHECK(ids.count(lp.compOf) == 1);
                const Layer* from = c->layer(LayerId::unpack(ids[lp.compOf]));
                AUREA_CHECK(from && from->kind == LayerKind::Composition);
                if (!from) return;
                const CompositionId nested = from->nested.composition;
                const LayerId nid = c->add_layer(LayerKind::Composition, lp.name);
                Layer* n = c->layer(nid);
                n->nested.composition = nested;
                n->transform.anchor = Vec3{c->width() * .5f, c->height() * .5f, 0};
                n->transform.position = n->transform.anchor;
                c->rebuild_draw_order();
                idv = nid.pack();
            } else if (lp.kind == "null") {
                const auto id = e.add_null(lp.d3);
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "model") {
                ModelImport mi;
                mi.path = lp.model;
                mi.displayName = lp.name;
                std::string detail;
                const auto id = e.import_model(mi, nullptr, &detail);
                if (!id.ok()) std::printf("    %s: import_model falhou: %s\n", lp.id.c_str(), detail.c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "camera") {
                const auto id = e.add_camera();
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "light") {
                const auto id = e.add_light(lp.lightKind);
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "shape3d") {
                const auto id = e.add_shape3d(lp.s3dKind, lp.name.c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
                if (lp.hasS3dColor || !lp.s3dImage.empty()) {
                    const Status st = e.set_shape3d_part_style(idv, -1, lp.hasS3dColor ? lp.s3dColor : nullptr,
                                                               lp.s3dImage.empty() ? nullptr : lp.s3dImage.c_str());
                    if (!st.ok()) std::printf("    %s: estilo da forma: %s\n", lp.id.c_str(), std::string(st.message()).c_str());
                    AUREA_CHECK(st.ok());
                }
                if (lp.s3dRough >= 0) {
                    scene3d::Shape3DSpec spec;
                    AUREA_CHECK(e.query_shape3d(idv, spec));
                    spec.roughness = lp.s3dRough;
                    if (lp.s3dMetal >= 0) spec.metallic = lp.s3dMetal;
                    AUREA_CHECK(e.set_shape3d(idv, spec).ok());
                }
            } else if (lp.kind == "particles") {
                const auto id = e.add_particles(lp.particlePreset);
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "video" || lp.kind == "audio") {
                VideoImport vi;
                vi.sourcePath = lp.media;
                vi.displayName = s8(fs::u8path(lp.media).filename());   // o nome do arquivo; a camada leva o nome do plano
                const auto id = lp.kind == "video" ? e.import_video(vi) : e.import_audio(vi);
                if (!id.ok()) std::printf("    %s: importar %s falhou: %s\n", lp.id.c_str(), lp.media.c_str(),
                                          std::string(id.status().message()).c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else if (lp.kind == "adjust") {
                const auto id = e.add_effect_adjustment_layer(lp.name.c_str(), lp.adjKey.c_str(), lp.adj3d);
                if (!id.ok()) std::printf("    %s: ajuste %s falhou\n", lp.id.c_str(), lp.adjKey.c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
            } else {
                ImagePixels px;
                AUREA_CHECK(load_image(lp.png.c_str(), px, nullptr));
                const auto id = e.import_image(px.rgba.data(), px.width, px.height, lp.name.c_str(), lp.png.c_str());
                AUREA_CHECK(id.ok());
                if (!id.ok()) return;
                idv = *id;
                const Layer* l = pindown::current(e)->layer(LayerId::unpack(idv));
                const Asset* a = l ? e.project()->asset(l->source) : nullptr;
                AUREA_CHECK(a && a->video.width == px.width && a->video.height == px.height);
            }
            ids[lp.id] = idv;
            const LayerId lid = LayerId::unpack(idv);
            {
                Command name;
                name.type = CommandType::LayerSetName;
                name.layer_ref.layer = lid;
                AUREA_CHECK(e.apply_command(name, lp.name.c_str()).ok());
            }
            Command range;
            range.type = CommandType::LayerSetTimeRange;
            range.layer_range.layer = lid;
            range.layer_range.start = FrameIndex{lp.start};
            range.layer_range.end = FrameIndex{lp.end};
            range.layer_range.offset = FrameIndex{lp.kind == "comp" ? lp.inner : lp.kind == "seq" ? 0 : lp.start};
            range.layer_range.setOffset = 1;
            AUREA_CHECK(e.apply_command(range).ok());
            if (!lp.remap.empty()) {
                AUREA_CHECK(e.set_time_remap(idv, true));
                const Layer* rl = pindown::current(e)->layer(lid);
                AUREA_CHECK(rl != nullptr);
                if (!rl) return;
                // Pontos que a curva já tinha (início/fim do clipe) saem depois.
                std::vector<i64> stale;
                {
                    std::vector<f32> q(5 + 7 * 4096);
                    const u32 n = e.query_time_remap(idv, q.data(), static_cast<u32>(q.size()));
                    for (u32 w = 5; w + 7 <= n; w += 7) stale.push_back(static_cast<i64>(q[w]));
                }
                std::vector<i64> mine;
                for (const auto& [f, v] : lp.remap) {
                    const i64 local = rl->local_time(FrameIndex{f}).value;
                    const bool ok = e.set_time_remap_value(idv, local, v);
                    if (!ok) std::printf("    %s: REMAP %lld -> %.2f falhou\n", lp.id.c_str(), static_cast<long long>(f), v);
                    AUREA_CHECK(ok);
                    mine.push_back(local);
                }
                for (i64 old : stale) {
                    if (std::find(mine.begin(), mine.end(), old) != mine.end()) continue;
                    std::vector<f32> q(5 + 7 * 4096);
                    const u32 n = e.query_time_remap(idv, q.data(), static_cast<u32>(q.size()));
                    for (u32 w = 5, k = 0; w + 7 <= n; w += 7, ++k)
                        if (static_cast<i64>(q[w]) == old) { AUREA_CHECK(e.remove_time_remap_key(idv, k)); break; }
                }
            }
            if (lp.frameBlend >= 0) AUREA_CHECK(e.set_frame_blend(idv, static_cast<u32>(lp.frameBlend)));
            if (lp.vectorBlur >= 0) AUREA_CHECK(e.set_vector_blur(idv, lp.vectorBlur));
            if (lp.clip) AUREA_CHECK(e.set_layer_clip_to_below(idv, true));
            if (!lp.textKeys.empty()) {   // Texto de origem: cada chave troca o conteúdo
                Composition* c = pindown::current(e);
                Layer* t = c ? c->layer(LayerId::unpack(idv)) : nullptr;
                AUREA_CHECK(t && t->kind == LayerKind::Text);
                for (const auto& [frame, content] : lp.textKeys) {
                    TextKey key; text::capture_source_key(t->text, key);
                    key.frame = frame; key.content = content; key.alignment = static_cast<u32>(lp.align);
                    text::upsert_source_key(t->text, std::move(key));
                }
            }
            if (!lp.parent.empty()) {
                auto p = ids.find(lp.parent);
                AUREA_CHECK(p != ids.end());
                if (p != ids.end()) {
                    Command c;
                    c.type = CommandType::LayerSetParent;
                    c.layer_parent.layer = lid;
                    c.layer_parent.parent = LayerId::unpack(p->second);
                    AUREA_CHECK(e.apply_command(c).ok());
                }
            }
            if (lp.mb) AUREA_CHECK(e.set_motion_blur(idv, true));
            if (lp.d3 && lp.kind != "null") AUREA_CHECK(e.set_layer_3d(idv, true));
            if (lp.hasBlend) {
                Command c;
                c.type = CommandType::LayerSetBlendMode;
                c.layer_blend.layer = lid;
                c.layer_blend.mode = static_cast<BlendMode>(lp.blend);
                AUREA_CHECK(e.apply_command(c).ok());
            }
            for (const auto& [p, v] : lp.camParams) {
                Command c;
                c.type = CommandType::LayerSetCameraParam;
                c.shape_param.layer = lid; c.shape_param.param = p; c.shape_param.value = v;
                const Status st = e.apply_command(c);
                if (!st.ok()) std::printf("    %s: CAM %u falhou\n", lp.id.c_str(), p);
                AUREA_CHECK(st.ok());
            }
            for (const auto& [p, v] : lp.lightParams) {
                Command c;
                c.type = CommandType::LayerSetLightParam;
                c.shape_param.layer = lid; c.shape_param.param = p; c.shape_param.value = v;
                const Status st = e.apply_command(c);
                if (!st.ok()) std::printf("    %s: LP %u falhou\n", lp.id.c_str(), p);
                AUREA_CHECK(st.ok());
            }
            for (const auto& [m, p, v] : lp.matParams) {
                const Status st = e.set_material_param(idv, m, p, v);
                if (!st.ok()) std::printf("    %s: MAT %u %u falhou: %s\n", lp.id.c_str(), m, p, std::string(st.message()).c_str());
                AUREA_CHECK(st.ok());
            }
            if (lp.hasPoi) {
                AUREA_CHECK(e.set_camera_two_node(idv, true));
                AUREA_CHECK(e.set_camera_poi(idv, lp.poi[0], lp.poi[1], lp.poi[2], false));
            }

            // Valor parado de cada propriedade = a primeira chave (ou STATIC).
            auto first = [&](const char* p, f32 fallback) {
                if (auto k = lp.keys.find(p); k != lp.keys.end() && !k->second.empty()) return k->second.front().value;
                if (auto s = lp.statics.find(p); s != lp.statics.end()) return s->second;
                return fallback;
            };
            const Layer* cur = pindown::current(e)->layer(lid);
            Command t;
            t.type = CommandType::LayerSetTransform;
            t.transform.layer = lid;
            if (is_3d_kind(lp.kind) || lp.d3) {
                // 3D: o que não vem no plano fica como o motor criou (câmera
                // recuada em Z, modelo enquadrado, escala do import).
                const Transform tr = cur ? cur->transform : Transform{};
                t.transform.x = first("px", tr.position.x); t.transform.y = first("py", tr.position.y);
                t.transform.z = first("pz", tr.position.z);
                t.transform.sx = first("sx", tr.scale.x); t.transform.sy = first("sy", tr.scale.y);
                t.transform.sz = first("sz", tr.scale.z);
                t.transform.rx = first("rx", tr.rotation.x); t.transform.ry = first("ry", tr.rotation.y);
                t.transform.rz = first("rz", first("rot", tr.rotation.z));
                t.transform.ax = lp.hasAnchor ? lp.ax : tr.anchor.x;
                t.transform.ay = lp.hasAnchor ? lp.ay : tr.anchor.y;
                t.transform.az = tr.anchor.z;
            } else {
                t.transform.x = first("px", plan.w * 0.5f); t.transform.y = first("py", plan.h * 0.5f); t.transform.z = 0;
                t.transform.sx = first("sx", lp.base); t.transform.sy = first("sy", lp.base); t.transform.sz = 1;
                t.transform.rx = 0; t.transform.ry = 0; t.transform.rz = first("rot", 0);
                t.transform.ax = lp.hasAnchor ? lp.ax : (cur ? cur->transform.anchor.x : 0);
                t.transform.ay = lp.hasAnchor ? lp.ay : (cur ? cur->transform.anchor.y : 0);
                t.transform.az = 0;
            }
            t.transform.opacity = first("opa", cur ? cur->transform.opacity : 1);
            AUREA_CHECK(e.apply_command(t).ok());

            // Efeitos com nome de parâmetro (FX/FXP/FXK).
            for (u32 fi = 0; fi < lp.fx.size(); ++fi) {
                const FxPlan& fp = lp.fx[fi];
                const EffectTypeId type = e.effects().find_key(fp.key);
                const ParameterRegistry* reg = e.effects().params(type);
                if (!reg) std::printf("    %s: efeito desconhecido %s\n", lp.id.c_str(), fp.key.c_str());
                AUREA_CHECK(reg != nullptr);
                if (!reg) continue;
                u32 fxId = kInvalidIndex;
                const Layer* l = pindown::current(e)->layer(lid);
                // A camada já nasce com o efeito (ajuste, Nuvem 3D)? Usa esse.
                const EffectInstance* existing = nullptr;
                if (l && fi == 0)
                    for (const EffectInstance& fx : l->effects)
                        if (fx.type == type) { existing = &fx; break; }
                if (existing) {
                    fxId = existing->id;
                } else {
                    Command add;
                    add.type = CommandType::EffectAdd;
                    add.effect_add.layer = lid;
                    add.effect_add.effectType = type;
                    add.effect_add.index = kInvalidIndex;
                    AUREA_CHECK(e.apply_command(add).ok());
                    l = pindown::current(e)->layer(lid);
                    AUREA_CHECK(l && !l->effects.empty());
                    if (!l || l->effects.empty()) continue;
                    fxId = l->effects.back().id;
                }
                auto index_of = [&](const std::string& id) {
                    const u32 i = reg->find(id);
                    if (i == kInvalidIndex) {
                        std::printf("    %s/%s: parâmetro desconhecido %s (tem:", lp.id.c_str(), fp.key.c_str(), id.c_str());
                        for (u32 k = 0; k < reg->count(); ++k) std::printf(" %s", reg->at(k).id);
                        std::printf(")\n");
                    }
                    return i;
                };
                for (const auto& [id, v] : fp.sets) {
                    const u32 pi = index_of(id);
                    AUREA_CHECK(pi != kInvalidIndex && !v.empty());
                    if (pi == kInvalidIndex || v.empty()) continue;
                    Command c;
                    if (v.size() == 1) {
                        c.type = CommandType::EffectSetParam;
                        c.effect_param.layer = lid;
                        c.effect_param.effect = EffectId{fxId, 0};
                        c.effect_param.paramIndex = pi;
                        c.effect_param.value = v[0];
                    } else {
                        c.type = CommandType::EffectSetColorParam;
                        c.effect_color.layer = lid;
                        c.effect_color.effect = EffectId{fxId, 0};
                        c.effect_color.paramIndex = pi;
                        c.effect_color.r = v[0];
                        c.effect_color.g = v.size() > 1 ? v[1] : 0.f;
                        c.effect_color.b = v.size() > 2 ? v[2] : 0.f;
                        c.effect_color.a = v.size() > 3 ? v[3] : 1.f;
                    }
                    const Status st = e.apply_command(c);
                    if (!st.ok()) std::printf("    %s/%s.%s: %s\n", lp.id.c_str(), fp.key.c_str(), id.c_str(), std::string(st.message()).c_str());
                    AUREA_CHECK(st.ok());
                }
                for (const auto& [idc, keys] : fp.keys) {
                    const u32 pi = index_of(idc.first);
                    AUREA_CHECK(pi != kInvalidIndex);
                    if (pi == kInvalidIndex) continue;
                    TrackRef ref;
                    ref.layer = lid;
                    ref.property = TrackProperty::EffectParam;
                    ref.effectIndex = fxId;
                    ref.effectParamIndex = param_track_key(pi, idc.second);
                    std::vector<Key> local = keys;
                    if (lp.kind == "comp" || lp.kind == "seq")
                        for (Key& k : local) k.frame += (lp.kind == "comp" ? lp.inner : 0) - lp.start;
                    const Status st = pindown::insert_keys(e, ref, local);
                    if (!st.ok()) std::printf("    %s/%s.%s: %s\n", lp.id.c_str(), fp.key.c_str(), idc.first.c_str(), std::string(st.message()).c_str());
                    AUREA_CHECK(st.ok());
                    keyCount += static_cast<u32>(keys.size());
                }
                if (!fp.lut.empty()) {
                    const Status st = e.import_color_lut(idv, fxId, fp.lut.c_str());
                    if (!st.ok()) std::printf("    %s: LUT %s: %s\n", lp.id.c_str(), fp.lut.c_str(), std::string(st.message()).c_str());
                    AUREA_CHECK(st.ok());
                }
            }

            // Chaves e expressões dos animadores de texto (tempo local = da composição).
            for (u32 ai = 0; ai < lp.anims.size(); ++ai) {
                for (const auto& [p, keys] : lp.anims[ai].keys) {
                    TrackRef ref;
                    ref.layer = lid; ref.property = TrackProperty::TextAnimParam; ref.effectIndex = ai; ref.effectParamIndex = anim_key(p);
                    const Status st = pindown::insert_keys(e, ref, keys);
                    if (!st.ok()) std::printf("    %s animador %u.%u: %s\n", lp.id.c_str(), ai, p, std::string(st.message()).c_str());
                    AUREA_CHECK(st.ok());
                    keyCount += static_cast<u32>(keys.size());
                }
                for (const auto& [p, src] : lp.anims[ai].exprs) {
                    expr::Diagnostic diag;
                    const Status st = e.set_expression(idv, static_cast<u32>(TrackProperty::TextAnimParam), ai, anim_key(p), src.c_str(), &diag);
                    if (!st.ok()) std::printf("    %s expressão %u.%u: %s\n", lp.id.c_str(), ai, p, std::string(st.message()).c_str());
                    AUREA_CHECK(st.ok());
                }
            }

            u32 blurFx = kInvalidIndex;
            if (lp.keys.count("blur") || lp.statics.count("blur")) {
                Command add;
                add.type = CommandType::EffectAdd;
                add.effect_add.layer = lid;
                add.effect_add.effectType = e.effects().find_key(effect_keys::kGaussianBlur);
                add.effect_add.index = kInvalidIndex;
                AUREA_CHECK(e.apply_command(add).ok());
                const Layer* l = pindown::current(e)->layer(lid);
                AUREA_CHECK(l && !l->effects.empty());
                if (!l || l->effects.empty()) return;
                blurFx = l->effects.back().id;
                Command v;
                v.type = CommandType::EffectSetParam;
                v.effect_param.layer = lid;
                v.effect_param.effect = EffectId{blurFx, 0};
                v.effect_param.paramIndex = 0;
                v.effect_param.value = first("blur", 0);
                AUREA_CHECK(e.apply_command(v).ok());
            }
            for (const auto& [prop, keys] : lp.keys) {
                TrackRef ref;
                ref.layer = lid;
                if (prop == "blur") {
                    ref.property = TrackProperty::EffectParam;
                    ref.effectIndex = blurFx;
                    ref.effectParamIndex = param_track_key(0, 0);
                } else if (prop.rfind("mat.", 0) == 0) {
                    // mat.<material>.<canal>: Layer.hpp (6..8 cor da emissão, 9 força).
                    u32 m = 0, ch = 0;
                    std::sscanf(prop.c_str() + 4, "%u.%u", &m, &ch);
                    ref.property = TrackProperty::MaterialParam;
                    ref.effectIndex = m;
                    ref.effectParamIndex = ch;
                } else if (prop == "trim0" || prop == "trim1") {
                    ref.property = TrackProperty::VectorParam;
                    ref.effectIndex = 0;
                    ref.effectParamIndex = prop == "trim0" ? kVecTrimStart : kVecTrimEnd;
                } else if (const u32 sp = shape_param(prop); sp != kInvalidIndex) {
                    ref.property = TrackProperty::ShapeParam;
                    ref.effectIndex = 0;
                    ref.effectParamIndex = sp;
                } else if (!transform_prop(prop, ref)) {
                    std::printf("    %s: propriedade desconhecida %s\n", lp.id.c_str(), prop.c_str());
                    AUREA_CHECK(false);
                    continue;
                }
                // Grupo e sequência começam no quadro 0 de dentro: a chave anda junto.
                std::vector<Key> local = keys;
                if (lp.kind == "comp" || lp.kind == "seq")
                    for (Key& k : local) k.frame += (lp.kind == "comp" ? lp.inner : 0) - lp.start;
                const Status s = pindown::insert_keys(e, ref, local);
                if (!s.ok()) std::printf("    %s.%s: %s\n", lp.id.c_str(), prop.c_str(), std::string(s.message()).c_str());
                AUREA_CHECK(s.ok());
                keyCount += static_cast<u32>(keys.size());
            }
        }
        // Importar vídeo estica a composição até o fim do clipe: volta à do plano.
        if (pindown::current(e)->duration().value != static_cast<i64>(plan.frames)) AUREA_CHECK(e.apply_command(dur).ok());
        AUREA_CHECK_EQ(pindown::current(e)->duration().value, static_cast<i64>(plan.frames));
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{0}, plan.fps);
        AUREA_CHECK(e.apply_command(seek).ok());
        std::error_code ec;
        fs::create_directories(fs::u8path(aureaPath).parent_path(), ec);
        fs::remove(fs::u8path(aureaPath), ec);
        AUREA_CHECK(e.save_project(aureaPath).ok());
        std::printf("    %u camadas, %u keys, salvo em %s\n", pindown::current(e)->layers().count(), keyCount, aureaPath);
        e.shutdown();

        std::vector<package::MediaRef> refs;
        AUREA_CHECK(package::list_media(aureaPath, refs).ok());
        std::vector<package::MediaFile> files;
        for (const auto& m : refs) files.push_back({m.stored, m.stored, s8(fs::u8path(m.stored).filename())});
        package::ExportResult ex;
        AUREA_CHECK(package::write_package(aureaPath, packagePath, title, AUREA_VERSION_LABEL, files, &ex).ok());
        std::printf("    pacote %s: %u mídias, %u puladas, %llu bytes\n", packagePath, ex.included, ex.skipped,
                    static_cast<unsigned long long>(ex.bytes));
        AUREA_CHECK_EQ(ex.skipped, 0u);
    }

    if (!checkDir || !*checkDir) return;
    const fs::path check = fs::u8path(checkDir);
    std::error_code ec;
    fs::remove_all(check / "import", ec);
    fs::remove_all(check / "frames", ec);
    fs::create_directories(check / "import", ec);
    fs::create_directories(check / "frames", ec);
    const std::string reopened = s8(check / "import" / "projeto.aurea");
    package::ImportResult in;
    AUREA_CHECK(package::read_package(packagePath, reopened, s8(check / "import" / "media"), in).ok());
    std::printf("    importado: %u mídias religadas, %u ausentes\n", in.relinked, in.missing);
    AUREA_CHECK_EQ(in.missing, 0u);

    Engine e;
    AUREA_CHECK(init_host(e, wav));
    AUREA_CHECK(e.load_project(reopened.c_str()).ok());
    AUREA_CHECK_EQ(e.last_load_missing_assets(), 0u);
    Composition* comp = pindown::current(e);
    AUREA_CHECK(comp != nullptr);
    if (!comp) return;
    u32 layers = 0, keys = 0;
    comp->layers().for_each([&](LayerId, const Layer& l) {
        ++layers;
        for (u32 i = 0; i < l.tracks.size(); ++i) keys += static_cast<u32>(l.tracks.at(i).keys.size());
    });
    std::printf("    reaberto: %u camadas, %u keys, %lld quadros\n", layers, keys, static_cast<long long>(comp->duration().value));
    auto env_u32 = [](const char* name, u32 fallback) {
        const char* v = std::getenv(name);
        return v && *v ? static_cast<u32>(std::strtoul(v, nullptr, 10)) : fallback;
    };
    const u32 step = std::max(1u, env_u32("AUREA_MOTION_CHECK_STEP", 1));
    const u32 firstFrame = env_u32("AUREA_MOTION_CHECK_FIRST", 0);
    const u32 lastFrame = std::min(plan.frames, env_u32("AUREA_MOTION_CHECK_LAST", plan.frames - 1) + 1);
    for (u32 f = firstFrame; f < lastFrame; f += step) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{static_cast<i64>(f)}, plan.fps);
        AUREA_CHECK(e.apply_command(seek).ok());
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        const u32 maxDim = std::min(std::max(plan.w, plan.h), env_u32("AUREA_MOTION_CHECK_MAX", 1u << 30));
        const Status s = e.capture_frame_rgba(maxDim, rgba, w, h);
        if (!s.ok()) std::printf("    quadro %u: %s\n", f, std::string(s.message()).c_str());
        AUREA_CHECK(s.ok() && std::max(w, h) == maxDim);
        if (!s.ok()) break;
        std::vector<u8> png;
        AUREA_CHECK(encode_png(rgba.data(), w, h, false, png).ok());
        char name[32];
        std::snprintf(name, sizeof name, "f_%05u.png", f);
        std::ofstream o(check / "frames" / name, std::ios::binary);
        o.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    }
    e.shutdown();
}

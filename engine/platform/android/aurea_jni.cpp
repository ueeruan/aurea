// =============================================================================
//  Aurea / platform / android / aurea_jni.cpp
//
//  A ponte entre Kotlin e o motor C++.
//
//  Este arquivo é BURRO de propósito: traduz tipos e chama o motor. Toda regra
//  vive no C++ compartilhado, onde o iOS também a executa.
//
//  O que atravessa:
//   - comandos (UI → motor): um bloco contíguo de structs POD por lote;
//   - status/perf (motor → UI): structs POD escritos em buffers diretos;
//   - consultas (layers, efeitos, parâmetros): linhas POD + blob de texto.
//
//  NENHUM BITMAP ATRAVESSA. O preview vai do renderer direto para o
//  ANativeWindow do SurfaceView, pela thread de render do próprio motor.
// =============================================================================
#include "aurea/animation/TemporalEase.hpp"
#include "aurea/scene3d/PbrArchive.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/text/TextMotion.hpp"
#include <jni.h>
#include "aurea/DefaultNames.hpp"
#if defined(__ANDROID__)
#include <android/bitmap.h>
#include <android/imagedecoder.h>
#include <fcntl.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <sys/system_properties.h>

#include "AAudioOutput.hpp"
#include "aurea/export/FFmpegExportSink.hpp"
extern "C" {
#include <libavcodec/jni.h>
}
#include "MediaCodecSource.hpp"
#include "ExportAssetSource.hpp"
#else
// Aurea PC (aurea.dll da interface Compose Desktop): platform/desktop.
#include "DesktopJniPlatform.hpp"
#include "aurea/export/FFmpegExportSink.hpp"
#endif
#include "VulkanBackend.hpp"
#if defined(AUREA_GPU_GLES)
#include "GlesBackend.hpp"
#endif

#include "aurea/Engine.hpp"
#include "aurea/ai/IllustratedPose.hpp"
#include "aurea/timeline/ShapeGeometry.hpp"
#include "aurea/bridge/BridgePods.hpp"
#include "aurea/media/MediaCut.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Version.hpp"
#include "aurea/core/SafeAlloc.hpp"
#include "aurea/core/GestureMath.hpp"
// Omega aparência: ímã dos gestos e código de cor (contas puras).
#include "aurea/core/ColorCode.hpp"
#include "aurea/core/SnapMath.hpp"
#include "aurea/core/Trackball.hpp"
#include "aurea/export/BitratePolicy.hpp"
#include "aurea/export/ExportAttempts.hpp"
#include "aurea/export/ExportWatchdog.hpp"
#include "aurea/export/ExportCheckpoint.hpp"
#include "aurea/project/ProjectTrash.hpp"
#include "aurea/project/EffectCategories.hpp"
#include "aurea/hyper/Hyper.hpp"
#include "aurea/hyper/HyperNeural.hpp"
#include "aurea/rig/Mocap.hpp"
#if defined(__ANDROID__)
#include <unistd.h>
#include <dlfcn.h>
#endif
#include <cmath>
#include <vector>
#include "aurea/ui/BuiltinPropertySchema.hpp"
#include "aurea/tracking/CameraTrackData.hpp"

#include <cstdio>
#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <filesystem>
#include <cstdlib>
#include <csignal>
#include "aurea/platform/AndroidVideoCompatibility.hpp"

using namespace aurea;

namespace {
jstring utf_string(JNIEnv* env, const char* text);

// -----------------------------------------------------------------------------
// JVM
// -----------------------------------------------------------------------------
JavaVM* g_vm = nullptr;

/// O jni.h do NDK recebe `JNIEnv**`; o do JDK (Aurea PC), `void**`.
inline jint attach_current_thread(JavaVM* vm, JNIEnv** env) noexcept {
#if defined(__ANDROID__)
    return vm->AttachCurrentThread(env, nullptr);
#else
    return vm->AttachCurrentThread(reinterpret_cast<void**>(env), nullptr);
#endif
}
jclass g_engineClass = nullptr;          // referência global: FindClass numa thread
jmethodID g_openContentFd = nullptr;     // nativa usaria o class loader do sistema
jmethodID g_decodeImage = nullptr;       // AureaEngine.decodeImage(String): ByteArray?
jclass g_faceClass = nullptr;            // hyper/HyperFaceDetector (AureaHyper, etapa Face)
jmethodID g_faceDetect = nullptr;        // detect(ShortArray, Int, Int, Int): FloatArray?

#if defined(__ANDROID__)
void android_log_sink(LogLevel level, const char* message, void*) {
    int prio = ANDROID_LOG_INFO;
    switch (level) {
        case LogLevel::Trace: prio = ANDROID_LOG_VERBOSE; break;
        case LogLevel::Debug: prio = ANDROID_LOG_DEBUG;   break;
        case LogLevel::Info:  prio = ANDROID_LOG_INFO;    break;
        case LogLevel::Warn:  prio = ANDROID_LOG_WARN;    break;
        case LogLevel::Error: prio = ANDROID_LOG_ERROR;   break;
        case LogLevel::Fatal: prio = ANDROID_LOG_FATAL;   break;
    }
    __android_log_write(prio, "AureaEngine", message);
}
#endif

/// Abre uma URI content:// pelo ContentResolver (lado Kotlin) e devolve um
/// descritor que passa a ser nosso. Chamado das threads do motor (sondagem,
/// abertura de decoder), que podem não estar presas à JVM.
int open_content_fd(const char* uri, void*) {
    if (!g_vm || !g_engineClass || !g_openContentFd) return -1;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (attach_current_thread(g_vm, &env) != JNI_OK) return -1;
        attached = true;
    }
    int fd = -1;
    jstring juri = utf_string(env, uri);
    if (juri) {
        fd = env->CallStaticIntMethod(g_engineClass, g_openContentFd, juri);
        if (env->ExceptionCheck()) {
            // Exceção Java atravessando a fronteira: limpa (senão a ART aborta
            // na próxima chamada JNI) e registra — nunca some em silêncio.
            env->ExceptionClear();
            AUREA_LOG_WARN("openContentFd: excecao Java (midia vira placeholder)");
            fd = -1;
        }
        env->DeleteLocalRef(juri);
    }
    // A thread nativa precisa se soltar antes de terminar, ou a ART aborta.
    if (attached) g_vm->DetachCurrentThread();
    return fd;
}

/// 0.3.2 (CheckpointManager): identidade LIMITADA de uma fonte content:// para
/// a chave do checkpoint, pelo MESMO caminho que o export usa para abri-la (o
/// fd do ContentResolver). fstat dá tamanho e data quando o provedor entrega
/// um arquivo regular (MediaStore, pasta local) e os blocos amostrados saem por
/// leitura posicional. Pipe/provedor virtual (nuvem) não tem isso: NotSupported
/// e o motor exporta sem retomar (recomeça do zero na próxima vez).
Status content_source_identity(const std::string& uri, export_checkpoint::SourceIdentity& out,
                               const std::atomic<bool>* cancel) noexcept {
    if (uri.rfind("content:", 0) != 0) return Status{Errc::NotSupported, "fonte por URI nao content://"};
    if (cancel && cancel->load(std::memory_order_acquire)) return Errc::Cancelled;
    const int fd = open_content_fd(uri.c_str(), nullptr);
    if (fd < 0) return Errc::MediaSourceMissing;
    const Status s = export_checkpoint::fd_identity(fd, out, cancel, nullptr);
    ::close(fd);
    return s;
}

/// Pede à plataforma os pixels de uma imagem do projeto (reabrir projeto).
/// Cópia durável só quando a recuperação de export está ligada (hoje nunca).
std::atomic<bool> g_copyExportSources{false};
Result<std::string> preserve_export_asset(const std::string& source, const std::string& documents,
                                        const std::atomic<bool>* cancel) noexcept {
#if defined(__ANDROID__)
    if (!g_copyExportSources.load(std::memory_order_acquire))
        return android_export::validate_asset(source, cancel, &open_content_fd);
    return android_export::preserve_asset(source, documents, cancel, &open_content_fd);
#else
    // PC: as fontes são arquivos comuns (sem content://); o export as lê no lugar.
    (void)documents;
    if (cancel && cancel->load(std::memory_order_acquire)) return Status{Errc::Cancelled};
    if (source.rfind("content:", 0) == 0) return Status{Errc::NotSupported};
    return source;
#endif
}

/// Pede à plataforma os pixels de uma imagem do projeto (reabrir projeto).
/// Resposta: 12 bytes (largura, altura, orientação EXIF 1..8 em u32
/// little-endian) + RGBA8 reto CRU (quem gira é o motor, ImageResample.hpp).
bool load_image(const char* source, ImagePixels& out, void*) {
    if (!g_vm || !g_engineClass || !g_decodeImage) return false;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (attach_current_thread(g_vm, &env) != JNI_OK) return false;
        attached = true;
    }
    bool ok = false;
    if (jstring js = utf_string(env, source)) {
        auto arr = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_engineClass, g_decodeImage, js));
        if (env->ExceptionCheck()) {
            // Tipicamente OutOfMemoryError do ByteArray da imagem grande.
            env->ExceptionClear();
            AUREA_LOG_WARN("decodeImage: excecao Java (imagem vira placeholder)");
            arr = nullptr;
        }
        if (arr) {
            const jsize n = env->GetArrayLength(arr);
            if (n > 12) {
                u8 header[12];
                env->GetByteArrayRegion(arr, 0, 12, reinterpret_cast<jbyte*>(header));
                const auto le32 = [&](int at) {
                    return header[at] | (header[at + 1] << 8) | (header[at + 2] << 16) | (static_cast<u32>(header[at + 3]) << 24);
                };
                const u32 w = le32(0), h = le32(4), orientation = le32(8);
                // Em u64: no armeabi-v7a o usize é de 32 bits e w*h*4 daria a volta.
                const u64 bytes64 = static_cast<u64>(w) * h * 4;
                const usize bytes = static_cast<usize>(bytes64);
                // 0.5.3: a cópia nativa da foto (até 64 MB) sem lançar. Este arquivo é
                // -fno-exceptions e o chamador (load_project) é noexcept: o resize que
                // falhava com o ByteArray da foto ainda vivo fechava o app ao reabrir um
                // projeto com duas fotos grandes. Sem memória a foto vira placeholder.
                if (w && h && bytes64 + 12 == static_cast<u64>(n) && try_resize_bytes(out.rgba, bytes)) {
                    out.width = w;
                    out.height = h;
                    out.orientation = orientation >= 1 && orientation <= 8 ? static_cast<u8>(orientation) : u8{1};
                    env->GetByteArrayRegion(arr, 12, static_cast<jsize>(bytes), reinterpret_cast<jbyte*>(out.rgba.data()));
                    if (env->ExceptionCheck()) {
                        env->ExceptionClear();
                        out.rgba.clear();
                        out.width = out.height = 0;
                    } else {
                        ok = true;
                    }
                } else if (w && h && bytes64 + 12 == static_cast<u64>(n)) {
                    AUREA_LOG_WARN("decodeImage: sem memoria para a copia nativa (imagem vira placeholder)");
                }
            }
            env->DeleteLocalRef(arr);
        }
        env->DeleteLocalRef(js);
    }
    if (attached) g_vm->DetachCurrentThread();
    return ok;
}

// -----------------------------------------------------------------------------
// Contexto nativo: um por motor
// -----------------------------------------------------------------------------
struct NativeContext {
#if defined(__ANDROID__)
    android::AAudioOutput audioOut;    ///< antes do motor: o motor fecha a saída no shutdown
    android::MediaCodecFactory media;
#else
    std::unique_ptr<audio::AudioOutput> audioOut = windows::make_audio_output();
    windows::MediaFactory media;       ///< Media Foundation (decode de hardware do Windows)
#endif
    Engine engine;                    ///< morre antes da fábrica usada pelos workers
    std::string startupError;
    std::mutex surfaceMutex;
#if defined(__ANDROID__)
    ANativeWindow* window = nullptr;   ///< referência adquirida; devolvida no detach
    /// Janelas que a UI já largou e que o motor ainda pode estar usando (soltura
    /// adiada para a thread de render). Soltas quando não há mais troca pendente.
    std::vector<ANativeWindow*> retiredWindows;
#else
    bool window = false;               ///< alvo da apresentação no host anexado
#endif
    bool initialized = false;
    scene3d::ImportProgress importProgress;   ///< o import 3D em curso (um por vez)
};

[[nodiscard]] NativeContext* ctx_of(jlong handle) noexcept {
    return handle ? reinterpret_cast<NativeContext*>(static_cast<intptr_t>(handle)) : nullptr;
}

[[nodiscard]] void* buffer_ptr(JNIEnv* env, jobject buffer) noexcept {
    return buffer ? env->GetDirectBufferAddress(buffer) : nullptr;
}

[[nodiscard]] jlong buffer_capacity(JNIEnv* env, jobject buffer) noexcept {
    return buffer ? env->GetDirectBufferCapacity(buffer) : 0;
}

/// Buffer direto com pelo menos `bytes`, ou nullptr.
template <typename T>
[[nodiscard]] T* pod_buffer(JNIEnv* env, jobject buffer, jlong bytes) noexcept {
    void* p = buffer_ptr(env, buffer);
    if (!p || buffer_capacity(env, buffer) < bytes) return nullptr;
    return static_cast<T*>(p);
}

/// Linhas que cabem no buffer, limitadas ao pedido.
template <typename Row>
[[nodiscard]] u32 row_capacity(JNIEnv* env, jobject buffer, jint requested) noexcept {
    if (requested <= 0) return 0;
    const jlong fit = buffer_capacity(env, buffer) / static_cast<jlong>(sizeof(Row));
    return static_cast<u32>(std::min<jlong>(fit, requested));
}

#if defined(__ANDROID__)
const char* utf_chars(JNIEnv* env, jstring s) { return env->GetStringUTFChars(s, nullptr); }
void utf_release(JNIEnv* env, jstring s, const char* chars) { env->ReleaseStringUTFChars(s, chars); }
jstring utf_string(JNIEnv* env, const char* text) { return env->NewStringUTF(text); }
#else
// A JVM do PC fala "UTF-8 modificado": um emoji vira dois pedaços de 3 bytes que
// o Windows e o FFmpeg não leem (o vídeo com emoji no nome não abria). Aqui o
// texto passa por UTF-16, que é igual dos dois lados.
const char* utf_chars(JNIEnv* env, jstring s) {
    const jsize n = env->GetStringLength(s);
    const jchar* text = env->GetStringChars(s, nullptr);
    if (!text) return nullptr;
    const auto* wide = reinterpret_cast<const wchar_t*>(text);
    const int bytes = n ? WideCharToMultiByte(CP_UTF8, 0, wide, n, nullptr, 0, nullptr, nullptr) : 0;
    char* out = static_cast<char*>(std::malloc(static_cast<size_t>(bytes) + 1));
    if (out) {
        if (bytes) WideCharToMultiByte(CP_UTF8, 0, wide, n, out, bytes, nullptr, nullptr);
        out[bytes] = 0;
    }
    env->ReleaseStringChars(s, text);
    return out;
}
void utf_release(JNIEnv*, jstring, const char* chars) { std::free(const_cast<char*>(chars)); }
jstring utf_string(JNIEnv* env, const char* text) {
    if (!text) return nullptr;
    const int bytes = static_cast<int>(std::strlen(text));
    const int n = bytes ? MultiByteToWideChar(CP_UTF8, 0, text, bytes, nullptr, 0) : 0;
    std::wstring wide(static_cast<size_t>(n), L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, text, bytes, wide.data(), n);
    return env->NewString(reinterpret_cast<const jchar*>(wide.data()), n);
}
#endif

[[nodiscard]] std::string to_string(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* chars = utf_chars(env, s);
    if (!chars) return {};
    std::string result(chars);
    utf_release(env, s, chars);
    return result;
}

#if defined(__ANDROID__)
/// Emulador do Android Studio (goldfish/ranchu com gfxstream).
[[nodiscard]] bool running_on_emulator() noexcept {
    char value[PROP_VALUE_MAX]{};
    if (__system_property_get("ro.boot.qemu", value) > 0 && value[0] == '1') return true;
    if (__system_property_get("ro.kernel.qemu", value) > 0 && value[0] == '1') return true;
    if (__system_property_get("ro.hardware", value) > 0
        && (std::strcmp(value, "ranchu") == 0 || std::strcmp(value, "goldfish") == 0)) {
        return true;
    }
    return false;
}

/// 1.2.2 (2246: SIGSEGV em vkCreateAndroidSurfaceKHR ← recover_device_locked):
/// com a soltura adiada, a janela era devolvida ao Android enquanto a thread de
/// render recriava a superfície com ela. A referência agora espera a vez.
void drain_windows_locked(NativeContext& c, bool force) noexcept {
    if (!force && c.engine.surface_handoff_pending()) return;
    for (ANativeWindow* w : c.retiredWindows) ANativeWindow_release(w);
    c.retiredWindows.clear();
}
void release_window_locked(NativeContext& c, bool force = false) noexcept {
    if (c.window) {
        c.retiredWindows.push_back(c.window);
        c.window = nullptr;
    }
    drain_windows_locked(c, force);
}
#else
void release_window_locked(NativeContext& c, bool = false) noexcept { c.window = false; }
#endif

} // namespace

#include "aurea/timeline/CanvasFit.hpp"
#include "aurea/assistant/Assistant.hpp"
#define AUREA_JNI extern "C" JNIEXPORT
#define AUREA_FN(name) JNICALL Java_com_aurea_aurea_engine_AureaEngine_##name

AUREA_JNI jfloat AUREA_FN(clampPinchFactor)(JNIEnv*, jclass, jfloat factor, jfloat x, jfloat y, jfloat z, jboolean threeD) {
    return aurea::clamp_pinch_factor(factor, x, y, z, threeD == JNI_TRUE);
}

AUREA_JNI jfloatArray AUREA_FN(fitCanvas)(JNIEnv* env,jclass,jfloatArray values,jboolean fill) {
    if(!values||env->GetArrayLength(values)!=11)return env->NewFloatArray(0);
    std::array<float,11> a{};env->GetFloatArrayRegion(values,0,11,a.data());
    const auto fit=aurea::canvas_fit(a,fill==JNI_TRUE);
    auto result=env->NewFloatArray(5);if(result)env->SetFloatArrayRegion(result,0,5,fit.data());return result;
}

// Escala 3D de gesto no formato gravado (GestureMath.hpp): o volume nunca estica.
AUREA_JNI jfloatArray AUREA_FN(gestureScale3D)(JNIEnv* env, jclass, jint kind, jfloat x, jfloat y, jfloat z, jint axis, jfloat factor) {
    const bool follows = aurea::scale_z_follows_x(static_cast<aurea::LayerKind>(kind));
    const aurea::Vec3 s = aurea::gesture_scale_3d(aurea::Vec3{x, y, z}, axis, factor, follows);
    const jfloat out[3]{s.x, s.y, s.z};
    jfloatArray arr = env->NewFloatArray(3);
    if (arr) env->SetFloatArrayRegion(arr, 0, 3, out);
    return arr;
}

// Trackball do gizmo de girar (core/Trackball.hpp): um passo do arrasto e a parte sob o dedo.
AUREA_JNI jfloatArray AUREA_FN(trackballDrag)(JNIEnv* env, jclass, jfloatArray args) {
    if (!args || env->GetArrayLength(args) != static_cast<jsize>(aurea::trackball::kDragArgs)) return env->NewFloatArray(0);
    float in[aurea::trackball::kDragArgs]{};
    env->GetFloatArrayRegion(args, 0, aurea::trackball::kDragArgs, in);
    float out[aurea::trackball::kDragOut]{};
    if (!aurea::trackball::drag(in, out)) return env->NewFloatArray(0);
    jfloatArray arr = env->NewFloatArray(aurea::trackball::kDragOut);
    if (arr) env->SetFloatArrayRegion(arr, 0, aurea::trackball::kDragOut, out);
    return arr;
}

AUREA_JNI jint AUREA_FN(trackballHit)(JNIEnv* env, jclass, jfloatArray axes, jfloat x, jfloat y, jfloat radius, jfloat tolerance) {
    if (!axes || env->GetArrayLength(axes) < 9) return aurea::trackball::kNone;
    float a[9]{};
    env->GetFloatArrayRegion(axes, 0, 9, a);
    return aurea::trackball::hit_test(a, x, y, radius, tolerance);
}

AUREA_JNI jfloat AUREA_FN(clampPinchFactor3D)(JNIEnv*, jclass, jint kind, jfloat factor, jfloat x, jfloat y, jfloat z) {
    return aurea::clamp_pinch_factor_3d(factor, aurea::Vec3{x, y, z}, aurea::scale_z_follows_x(static_cast<aurea::LayerKind>(kind)));
}

namespace {
/// AureaHyper, etapa Face: o quadro R'G'B' vira um RGB565 de até 640 px (o
/// android.media.FaceDetector pede RGB_565 e largura par), o Kotlin acha os
/// rostos (hyper/HyperFaceDetector.kt) e as caixas voltam na escala do quadro.
/// Roda na thread do grafo: prende e solta a JVM como o open_content_fd.
u32 android_face_detector(void*, const u8* rgb, u32 width, u32 height, u32 stride,
                          hyper::FaceBox* boxes, u32 maxBoxes) noexcept {
    if (!g_vm || !g_faceClass || !g_faceDetect || !rgb || width < 16 || height < 16 || !boxes || maxBoxes == 0) return 0;
    const f32 scale = std::min(1.0f, 640.0f / static_cast<f32>(std::max(width, height)));
    const u32 w = std::max<u32>(16, static_cast<u32>(static_cast<f32>(width) * scale)) & ~1u;
    const u32 h = std::max<u32>(16, static_cast<u32>(static_cast<f32>(height) * scale));
    // w, h <= 640: no maximo 640x640 RGB565 (800 KB). O motor compila sem excecoes.
    std::vector<jshort> pixels(static_cast<size_t>(w) * h);
    for (u32 y = 0; y < h; ++y) {
        const u32 sy = std::min(height - 1, static_cast<u32>((static_cast<f32>(y) + 0.5f) / scale));
        const u8* row = rgb + static_cast<size_t>(sy) * stride;
        for (u32 x = 0; x < w; ++x) {
            const u32 sx = std::min(width - 1, static_cast<u32>((static_cast<f32>(x) + 0.5f) / scale));
            const u8* p = row + static_cast<size_t>(sx) * 3;
            pixels[static_cast<size_t>(y) * w + x] = static_cast<jshort>(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
        }
    }
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (attach_current_thread(g_vm, &env) != JNI_OK) return 0;
        attached = true;
    }
    u32 found = 0;
    if (jshortArray array = env->NewShortArray(static_cast<jsize>(pixels.size()))) {
        env->SetShortArrayRegion(array, 0, static_cast<jsize>(pixels.size()), pixels.data());
        auto* result = static_cast<jfloatArray>(env->CallStaticObjectMethod(g_faceClass, g_faceDetect, array,
            static_cast<jint>(w), static_cast<jint>(h), static_cast<jint>(std::min<u32>(maxBoxes, 16))));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            AUREA_LOG_WARN("hyper: detector de rostos lancou excecao (quadro sem rostos)");
            result = nullptr;
        }
        if (result) {
            // [x, y, largura, altura, confiança, yaw] por rosto, em pixels do quadro reduzido.
            const jsize n = env->GetArrayLength(result) / 6;
            std::vector<jfloat> v(static_cast<size_t>(std::max<jsize>(0, n)) * 6);
            if (n > 0) env->GetFloatArrayRegion(result, 0, n * 6, v.data());
            const f32 back = 1.0f / scale;
            for (jsize i = 0; i < n && found < maxBoxes; ++i) {
                const jfloat* f = v.data() + static_cast<size_t>(i) * 6;
                if (!(std::isfinite(f[0]) && std::isfinite(f[1]) && std::isfinite(f[2]) && std::isfinite(f[3])) ||
                    f[2] <= 0.0f || f[3] <= 0.0f) continue;
                hyper::FaceBox& b = boxes[found++];
                b = hyper::FaceBox{};
                b.x = f[0] * back;
                b.y = f[1] * back;
                b.width = f[2] * back;
                b.height = f[3] * back;
                b.confidence = std::isfinite(f[4]) ? std::clamp(f[4], 0.0f, 1.0f) : 0.0f;
                b.yawDegrees = std::isfinite(f[5]) ? f[5] : 0.0f;
            }
            env->DeleteLocalRef(result);
        }
        env->DeleteLocalRef(array);
    } else if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    if (attached) g_vm->DetachCurrentThread();
    return found;
}

/// NNAPI com um dispositivo ACELERADOR (NPU/DSP): só informa o medidor do
/// Hyper (EngineConfig::hyperNpuAvailable). dlopen: o app não passa a
/// depender da biblioteca (Android < 10 não tem a enumeração).
#if !defined(__ANDROID__)
/// PC: sem NNAPI; o medidor do Hyper conta só com GPU e CPU.
bool android_nnapi_accelerator() noexcept { return false; }
#else
bool android_nnapi_accelerator() noexcept {
    void* lib = dlopen("libneuralnetworks.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return false;
    using CountFn = int (*)(uint32_t*);
    using DeviceFn = int (*)(uint32_t, void**);
    using TypeFn = int (*)(const void*, int32_t*);
    auto count = reinterpret_cast<CountFn>(dlsym(lib, "ANeuralNetworks_getDeviceCount"));
    auto device = reinterpret_cast<DeviceFn>(dlsym(lib, "ANeuralNetworks_getDevice"));
    auto type = reinterpret_cast<TypeFn>(dlsym(lib, "ANeuralNetworksDevice_getType"));
    bool accelerator = false;
    uint32_t n = 0;
    if (count && device && type && count(&n) == 0) {
        for (uint32_t i = 0; i < n && !accelerator; ++i) {
            void* d = nullptr;
            int32_t t = 0;
            // ANEURALNETWORKS_DEVICE_ACCELERATOR = 4 (NeuralNetworksTypes.h).
            if (device(i, &d) == 0 && d && type(d, &t) == 0 && t == 4) accelerator = true;
        }
    }
    // NÃO dlclose: a NNAPI registra destrutores de TLS nas threads de binder;
    // descarregar a biblioteca deixa esses destrutores apontando para memória
    // desmapeada e o processo cai (SIGSEGV em pthread_key_clean_all) quando uma
    // thread de binder termina — visto no emulador API 35. Fica carregada.
    return accelerator;
}
#endif
} // namespace

AUREA_JNI jint JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
#if defined(__ANDROID__)
    if (av_jni_set_java_vm(vm, nullptr) < 0) return JNI_ERR;
#endif
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
#if defined(__ANDROID__)
    set_log_sink(&android_log_sink, nullptr);
#else
    set_log_sink(&desktop::log_sink, nullptr);
    // Media Foundation (vídeo/áudio) e o COM da thread que carregou a DLL.
    if (!windows::initialize_media()) AUREA_LOG_WARN("Media Foundation indisponivel: video e audio pelo FFmpeg");
    // abort() encerra sem passar pela JVM e sem deixar rastro: vira uma exceção
    // do Windows, e a JVM grava a pilha (hs_err) que o relatório de erro envia.
    std::signal(SIGABRT, [](int) { RaiseException(0xE0A0BEAD, EXCEPTION_NONCONTINUABLE, 0, nullptr); });
    // Esperas de 1 ms de verdade: sem isto o Windows 11 arredonda os timeouts
    // deste processo para 15,6 ms, e o acordar do quadro seguinte (a espera da
    // thread de render tocando) chega com até um quadro de atraso.
    timeBeginPeriod(1);
#endif
    if (jclass local = env->FindClass("com/aurea/aurea/engine/AureaEngine")) {
#if !defined(__ANDROID__)
        // Saindo: o ncnn (global da DLL) desligaria a GPU com o driver já
        // descarregado, e o programa caía ao fechar. A esta altura o Java já
        // gravou tudo, então o processo termina antes dos destrutores globais.
        std::atexit([] { TerminateProcess(GetCurrentProcess(), 0); });
#endif
        g_engineClass = static_cast<jclass>(env->NewGlobalRef(local));
        env->DeleteLocalRef(local);
        g_openContentFd = env->GetStaticMethodID(g_engineClass, "openContentFd", "(Ljava/lang/String;)I");
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            g_openContentFd = nullptr;
        }
        g_decodeImage = env->GetStaticMethodID(g_engineClass, "decodeImage", "(Ljava/lang/String;)[B");
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            g_decodeImage = nullptr;
        }
    }
    // AureaHyper: o detector de rostos da plataforma (android.media.FaceDetector,
    // hyper/HyperFaceDetector.kt) para a etapa Face (aurea/hyper/HyperNeural.hpp).
    if (jclass local = env->FindClass("com/aurea/aurea/hyper/HyperFaceDetector")) {
        g_faceClass = static_cast<jclass>(env->NewGlobalRef(local));
        env->DeleteLocalRef(local);
        g_faceDetect = env->GetStaticMethodID(g_faceClass, "detect", "([SIII)[F");
        if (env->ExceptionCheck()) { env->ExceptionClear(); g_faceDetect = nullptr; }
        if (g_faceDetect) hyper::set_face_detector(&android_face_detector, nullptr);
    } else if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    return JNI_VERSION_1_6;
}

// =============================================================================
// Ciclo de vida
// =============================================================================
AUREA_JNI jlong AUREA_FN(nativeCreate)(JNIEnv*, jclass) {
    auto* c = new (std::nothrow) NativeContext();
    if (!c) {
        AUREA_LOG_FATAL("nao foi possivel alocar o motor");
        return 0;
    }
#if defined(__ANDROID__)
    c->media.set_fd_opener(&open_content_fd, nullptr);
#endif
    AUREA_LOG_INFO("motor criado (v%s)", AUREA_VERSION_LABEL);
    // Preserve ARM64 heap tags. Kotlin must accept any nonzero handle,
    // including values whose signed jlong representation is negative.
    return static_cast<jlong>(reinterpret_cast<intptr_t>(c));
}

AUREA_JNI void AUREA_FN(nativeDestroy)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
    c->engine.shutdown();
    {
        std::lock_guard<std::mutex> lock(c->surfaceMutex);
        release_window_locked(*c, true);
    }
    delete c;
    AUREA_LOG_INFO("motor destruido");
}

/// Lê a sondagem do aparelho que o Kotlin mandou.
///
/// `probe` são os fatos medidos: [memória total, memória disponível]. Os
/// núcleos NÃO vêm por aqui de propósito: quem os mede é o próprio motor, lendo
/// `/sys/devices/system/cpu/*/cpufreq` — a mesma leitura, uma implementação só,
/// e o iOS usa a mesma. O que só o Android sabe é o limite de memória do
/// processo, e é isso que atravessa.
void read_probe(const jlong* probe, jsize len, PlatformInfo& info) noexcept {
    if (!probe || len < 2) return;
    info.totalMemoryBytes     = static_cast<u64>(probe[0]);
    info.availableMemoryBytes = static_cast<u64>(probe[1]);
}

/// Lê a tabela de codecs do MediaCodecList.
///
/// Sete `int` por linha: tag, é_encoder, hardware, largura, altura, bits,
/// instâncias simultâneas. Uma linha com tag 0 é o fim. O tag é o que liga a
/// linha ao decoder certo — quem manda não precisa saber a ordem da tabela.
void read_codecs(const jint* rows, jsize len, PlatformInfo& info) noexcept {
    if (!rows) return;
    const jsize entry = 7;
    for (jsize at = 0; at + entry <= len; at += entry) {
        const u32 tag = static_cast<u32>(rows[at]);
        if (tag == 0) break;
        const bool encoder = rows[at + 1] != 0;

        CodecCapability cap;
        cap.supported = true;
        cap.hardwareAccelerated = rows[at + 2] != 0;
        cap.maxWidth  = static_cast<u32>(rows[at + 3] > 0 ? rows[at + 3] : 0);
        cap.maxHeight = static_cast<u32>(rows[at + 4] > 0 ? rows[at + 4] : 0);
        cap.maxBitDepth = static_cast<u8>(rows[at + 5] > 0 ? rows[at + 5] : 8);
        cap.concurrentInstances = static_cast<u32>(rows[at + 6] > 0 ? rows[at + 6] : 0);

        if (encoder) {
            if (info.encoderCount >= 8) continue;
            cap.name = "MediaCodec (encoder de hardware)";
            info.encoders[info.encoderCount] = cap;
            info.set_encoder_tag(tag, info.encoderCount);
            ++info.encoderCount;
        } else {
            if (info.decoderCount >= 16) continue;
            cap.name = cap.hardwareAccelerated ? "MediaCodec (hardware)" : "MediaCodec (software)";
            info.decoders[info.decoderCount] = cap;
            info.set_decoder_tag(tag, info.decoderCount);
            ++info.decoderCount;
        }
    }
}

/// Inicializa o motor SEM superfície: instância e dispositivo Vulkan, renderer,
/// pipelines e a thread de render. A superfície chega depois, pelo SurfaceView.
///
/// `probe` e `codecs` são a medição que a UI fez do aparelho (uma vez só, e
/// guardada — ver `DeviceProfile` no Kotlin). Sem eles o motor decide no
/// conservador, o que num aparelho de verdade significa codec de hardware
/// ignorado e orçamento de memória menor que o possível.
AUREA_JNI jboolean AUREA_FN(nativeInitialize)(JNIEnv* env, jclass, jlong handle, jfloat refreshRate,
                                              jstring cacheDir, jstring documentsDir, jboolean debug,
                                              jlongArray probe, jintArray codecs, jstring pluginDir) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    if (c->initialized) return JNI_TRUE;
    c->startupError.clear();

    PlatformInfo info;
    bool hasInfo = false;
    if (probe) {
        const jsize n = env->GetArrayLength(probe);
        jlong* p = env->GetLongArrayElements(probe, nullptr);
        if (p) {
            read_probe(p, n, info);
            env->ReleaseLongArrayElements(probe, p, JNI_ABORT);
            hasInfo = true;
        }
    }
    if (codecs) {
        const jsize n = env->GetArrayLength(codecs);
        jint* rows = env->GetIntArrayElements(codecs, nullptr);
        if (rows) {
            read_codecs(rows, n, info);
            env->ReleaseIntArrayElements(codecs, rows, JNI_ABORT);
            hasInfo = true;
        }
    }

    EngineConfig config;
    char memoryBudget[PROP_VALUE_MAX]{};
    if (debug == JNI_TRUE) __system_property_get("debug.aurea.memory_budget_mb", memoryBudget);
    const auto memoryMiB = std::strtoul(memoryBudget, nullptr, 10);
    if (memoryMiB >= 96 && memoryMiB <= 1024) config.memoryBudgetBytes = memoryMiB << 20;
    config.enableTrackedGpuAdmission = true;
#if defined(AUREA_GPU_GLES)
    // A debug-only override exercises the real fallback through the app's UI,
    // decoder, surface lifecycle and MediaCodec export, without changing release preferences.
    char selectedBackend[PROP_VALUE_MAX]{};
    if (debug == JNI_TRUE) __system_property_get("debug.aurea.gpu", selectedBackend);
    const bool forceGles = std::strcmp(selectedBackend, "gles") == 0;
    config.backend = forceGles ? static_cast<GPUBackend*>(new (std::nothrow) gles::Backend())
                               : static_cast<GPUBackend*>(new (std::nothrow) vk::Backend());
#else
    config.backend = new (std::nothrow) vk::Backend();
#endif
    if (!config.backend) { c->startupError = "Sem memoria para inicializar a GPU"; return JNI_FALSE; }
    config.backendConfig.enableValidation = debug == JNI_TRUE;
    config.backendConfig.enableGpuTimers = true;
    // Device diagnostics only: isolate timestamp-query driver failures without
    // changing the scene, effects, shutter samples or release configuration.
    if (debug == JNI_TRUE) {
        char gpuTimers[PROP_VALUE_MAX]{};
        __system_property_get("debug.aurea.gpu_timers", gpuTimers);
        if (std::strcmp(gpuTimers, "0") == 0) {
            config.backendConfig.enableGpuTimers = false;
            AUREA_LOG_INFO("diagnostico: timestamps de GPU desativados");
        }
    }
    config.cacheDirectory = to_string(env, cacheDir);
    // Bionic canonicalizes Android's /data/user/0 alias to /data/data. Normalize
    // only the SDK-owned app cache PARENT before appending the scratch leaf;
    // resolving the leaf here would hide an unsafe redirected export directory
    // from the shared cleanup helper's strict symlink/canonical scope checks.
    if (!config.cacheDirectory.empty()) {
        const auto cacheParent = std::filesystem::u8path(config.cacheDirectory).parent_path();
        std::error_code cacheError;
        const auto trustedParent = std::filesystem::weakly_canonical(cacheParent, cacheError);
        if (!cacheError && trustedParent.is_absolute() && trustedParent != trustedParent.root_path())
            config.exportTemporaryDirectory = (trustedParent / "export").string();
        else
            AUREA_LOG_WARN("export cleanup: app cache parent unavailable error=%d", cacheError.value());
    }
    config.documentsDirectory = to_string(env, documentsDir);
    // Plugins de efeito instalados (files/plugins): lidos na inicialização.
    config.pluginDirectory = to_string(env, pluginDir);
    config.displayRefreshRate = refreshRate > 0.0f ? refreshRate : 60.0f;
    config.platformInfo = info;
    config.hasPlatformInfo = hasInfo;
    config.mediaFactory = &c->media;
    config.exportSinkFactory = &make_ffmpeg_export_sink;
    config.usePortableCompositionExport = true;
    config.exportAssetPathResolver = &preserve_export_asset;
    // 0.3.2 (CheckpointManager, export/ExportCheckpoint.hpp): o vídeo vai para
    // um registro de pacotes com checksum e o MP4 é montado e validado no fim.
    // O processo morrer (LMK, crash) ou o encoder falhar no meio não joga fora
    // o que já foi codificado: o mesmo export continua do último GOP íntegro.
    // Sem espaço para o registro, o motor exporta direto (sem retomada).
    config.enableResumableExport = true;
    config.exportSourceIdentity = &content_source_identity;
#if defined(__ANDROID__)
    config.audioOutput = &c->audioOut;
#else
    config.audioOutput = c->audioOut.get();
#endif
    config.defaultFontPath = config.cacheDirectory + "/Roboto-Regular.ttf";
    // The shared text engine finds the bundled Japanese fallback beside Roboto,
    // exactly as on iOS; it does not depend on the device's system font inventory.
#if defined(__ANDROID__)
    config.imageLoader = &load_image;
#else
    // PC: a UI copia a Roboto para o cache como no Android; sem ela, a fonte do Windows.
    if (!std::filesystem::exists(std::filesystem::u8path(config.defaultFontPath)))
        config.defaultFontPath = "C:/Windows/Fonts/segoeui.ttf";
    // Imagens do projeto são caminhos de arquivo: WIC decodifica direto.
    config.imageLoader = &windows::load_image;
#endif
    config.enableTelemetry = true;
    // AureaHyper: o medidor do aparelho conta com a NPU quando há (DeviceProfile::npu).
    config.hyperNpuAvailable = android_nnapi_accelerator();

    g_copyExportSources.store(config.enableExportRecovery, std::memory_order_release);
#if defined(__ANDROID__)
    // Sem recuperação, as cópias antigas não servem; com ela, teto de 2 GB.
    (void)android_export::prune_export_sources(config.documentsDirectory,
        config.enableExportRecovery ? (2ull << 30) : 0);
#endif
    if (const Status s = c->engine.initialize(config); !s.ok()) {
        c->startupError = std::string(s.message()) + ": " + std::string(s.detail());
        AUREA_LOG_ERROR("falha ao inicializar: %s", s.message().data());
        return JNI_FALSE;
    }
    GPUBackend* gpu = c->engine.gpu();
#if defined(AUREA_GPU_GLES)
    if (!gpu && !forceGles) {
        const auto failed = c->engine.read_status();
        const std::string vulkanError = std::string(to_string(failed.lastError)) + ": " + failed.lastErrorDetail;
        AUREA_LOG_WARN("Vulkan indisponivel (%s); tentando OpenGL ES 3.1", vulkanError.c_str());
        c->engine.shutdown();
        config.backend = new (std::nothrow) gles::Backend();
        if (!config.backend) { c->startupError = "Sem memoria para inicializar OpenGL ES"; return JNI_FALSE; }
        const Status fallback = c->engine.initialize(config);
        gpu = c->engine.gpu();
        if (!fallback.ok() || !gpu) {
            const auto failedGles = c->engine.read_status();
            c->startupError = "Vulkan: " + vulkanError + "; OpenGL ES: " +
                (fallback.ok() ? std::string(to_string(failedGles.lastError)) + ": " + failedGles.lastErrorDetail
                               : std::string(fallback.message()) + ": " + std::string(fallback.detail()));
            c->engine.shutdown();
            return JNI_FALSE;
        }
    }
#endif
    if (!gpu) {
        const auto status = c->engine.read_status();
        c->startupError = std::string(to_string(status.lastError)) + ": " + status.lastErrorDetail;
        AUREA_LOG_ERROR("sem GPU utilizavel: o preview nao tem como desenhar");
        c->engine.shutdown();
        return JNI_FALSE;
    }
#if !defined(__ANDROID__)
    // PC: o "vsync" da apresentação no host segue a taxa do monitor que a UI mediu.
    static_cast<vk::Backend*>(gpu)->set_host_refresh_rate(config.displayRefreshRate);
    AUREA_LOG_INFO("video: Media Foundation; previa apresentada no host (%s)", gpu->capabilities().deviceName.c_str());
#else
    // Caminho do vídeo (aurea/platform/AndroidVideoPath.hpp): o GL do DRIVER em
    // todo aparelho cujo backend importa AHardwareBuffer RGBA — Samsung, Mali,
    // Immortalis, PowerVR, Adreno, emulador. O driver converte o YUV (como no
    // app antigo); o Vulkan só amostra RGBA8. Por decoder, se o GL falhar:
    // planos pela CPU (hardware) → decoder de software.
    //
    // O zero-copy antigo (YCbCr externo no Vulkan) está aposentado: era ele o
    // trecho dependente de driver (preview piscando no Immortalis-G715,
    // listras no PowerVR GM9446, crash em Samsung, bytes crus no gfxstream).
    char manufacturer[PROP_VALUE_MAX]{}, sdk[PROP_VALUE_MAX]{};
    __system_property_get("ro.product.manufacturer", manufacturer);
    __system_property_get("ro.build.version.sdk", sdk);
    // Goldfish/gfxstream may advertise RGBA import while its external video
    // texture is black. Use readable software frames in the Android emulator.
    const bool emulatorVideo = running_on_emulator();
    const bool rgbaImport = gpu->capabilities().externalMemoryHardwareBuffer && !emulatorVideo;
    c->media.set_driver_gl(rgbaImport);
    c->media.set_zero_copy(false);
    bool diagnosticSoftwareFallback = false;
    if (debug == JNI_TRUE) {
        char softwareFallback[PROP_VALUE_MAX]{};
        __system_property_get("debug.aurea.force_sw_fallback", softwareFallback);
        diagnosticSoftwareFallback = std::strcmp(softwareFallback, "1") == 0;
    }
    c->media.set_diagnostic_software_fallback(diagnosticSoftwareFallback);
    if (diagnosticSoftwareFallback) AUREA_LOG_INFO("diagnostico: fallback software forcado com selecao de saida de producao");
    bool diagnosticVideoPixels = false;
    if (debug == JNI_TRUE) {
        char videoPixels[PROP_VALUE_MAX]{};
        __system_property_get("debug.aurea.video_pixels", videoPixels);
        diagnosticVideoPixels = std::strcmp(videoPixels, "1") == 0;
    }
    c->media.set_diagnostic_video_pixels(diagnosticVideoPixels);
    if (diagnosticVideoPixels) AUREA_LOG_INFO("diagnostico: pixels do FBO GL observados em PTS 1500000");
    // Sem o GL (backend GLES, sem importação): a regra de antes — Samsung no
    // decoder de software, o resto em planos pela CPU.
    c->media.set_software_only(emulatorVideo || (!rgbaImport && android::needs_software_video(manufacturer, std::atoi(sdk))));
    AUREA_LOG_INFO("video: %s%s", rgbaImport ? "caminho GL do driver (padrao)" : "planos pela CPU",
                   rgbaImport ? "; queda por decoder: planos pela CPU -> decoder de software"
                   : emulatorVideo ? " (decoder de software no emulador)" : " (backend sem importacao de AHardwareBuffer)");
#endif
    c->engine.start_render_thread();
    c->initialized = true;
    return JNI_TRUE;
}

/// Rede de segurança do app: o processo anterior morreu por crash nativo com
/// vídeo aberto → planos YUV pela CPU (sem AHardwareBuffer na GPU). Vale para
/// os decoders abertos depois desta chamada.
AUREA_JNI void AUREA_FN(nativeUseReadableVideoPlanes)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
#if defined(__ANDROID__)
    c->media.set_driver_gl(false);
    c->media.set_software_only(true);
    c->media.set_zero_copy(false);
    AUREA_LOG_INFO("video: decoder de software e planos proprios (modo seguro)");
#else
    // PC: o Media Foundation já entrega quadros legíveis pela CPU.
    AUREA_LOG_INFO("video: modo seguro sem efeito no PC");
#endif
}

AUREA_JNI void AUREA_FN(nativeShutdown)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
    c->engine.shutdown();
    c->initialized = false;
    std::lock_guard<std::mutex> lock(c->surfaceMutex);
    release_window_locked(*c, true);
}

AUREA_JNI void AUREA_FN(nativeSuspend)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) (void)c->engine.suspend();
}

AUREA_JNI void AUREA_FN(nativeInvalidate)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.invalidate();
}

AUREA_JNI jstring AUREA_FN(nativeBuiltinPropertySchema)(JNIEnv* env, jclass) {
    const auto json = aurea::ui::builtin_property_schema_json();
    return utf_string(env, json.empty() ? "" : json.data());
}

AUREA_JNI jstring AUREA_FN(nativeStartupError)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle);
    return utf_string(env, c ? c->startupError.c_str() : "JNI nativeCreate: native engine context allocation failed");
}

AUREA_JNI void AUREA_FN(nativeResume)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) (void)c->engine.resume();
}

// Fase 8B §13: nível de ComponentCallbacks2.onTrimMemory → ordem de despejo do
// motor. Devolve os bytes liberados (caches de CPU + GPU medida no backend).
AUREA_JNI jlong AUREA_FN(nativeTrimMemory)(JNIEnv*, jclass, jlong handle, jint level) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    return static_cast<jlong>(c->engine.trim_memory(static_cast<i32>(level)).total);
}

AUREA_JNI void AUREA_FN(nativeReportMemoryHeadroom)(JNIEnv*, jclass, jlong handle,
    jlong available, jlong critical, jboolean lowMemory) {
    if (NativeContext* c = ctx_of(handle)) c->engine.report_memory_headroom(
        available > 0 ? static_cast<u64>(available) : 0,
        critical > 0 ? static_cast<u64>(critical) : 0, lowMemory == JNI_TRUE);
}

// Fase 8B §12/§15: uso e orçamento por categoria de memória do motor, para a
// tela Ajustes › Armazenamento. `out`: [usado, orçamento] × categoria
// (MemoryClass, na ordem do enum). Devolve o número de categorias escritas.
AUREA_JNI jint AUREA_FN(nativeMemoryReport)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    constexpr jint kClasses = static_cast<jint>(MemoryClass::_Count);
    if (env->GetArrayLength(out) < kClasses * 2) return 0;
    jlong v[kClasses * 2];
    MemoryManager& m = c->engine.memory();
    for (jint i = 0; i < kClasses; ++i) {
        v[i * 2] = static_cast<jlong>(m.used(static_cast<MemoryClass>(i)));
        v[i * 2 + 1] = static_cast<jlong>(m.budget(static_cast<MemoryClass>(i)));
    }
    env->SetLongArrayRegion(out, 0, kClasses * 2, v);
    return kClasses;
}

// =============================================================================
// Superfície
// =============================================================================
AUREA_JNI jboolean AUREA_FN(nativeAttachSurface)(JNIEnv* env, jclass, jlong handle, jobject surface,
                                                 jint width, jint height) {
    NativeContext* c = ctx_of(handle);
    if (!c || !surface) return JNI_FALSE;
#if !defined(__ANDROID__)
    // Aurea PC: `surface` é só um marcador da UI. O motor desenha num alvo
    // próprio que a UI lê (DesktopFrames.nativeAcquireFrame) e compõe por
    // baixo da interface; nenhuma janela recebe o quadro.
    (void)env;
    if (width <= 0 || height <= 0) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(c->surfaceMutex);
    const Status s = c->engine.attach_surface(vk::Backend::host_present_window(), static_cast<u32>(width),
                                              static_cast<u32>(height));
    if (!s.ok()) {
        AUREA_LOG_ERROR("superficie recusada: %s", s.message().data());
        return JNI_FALSE;
    }
    c->window = true;
    return JNI_TRUE;
#else
    // `fromSurface` adquire uma referência: guardada até o detach. Sem ela o
    // Vulkan desenharia numa janela que o sistema já destruiu.
    ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
    if (!window) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(c->surfaceMutex);
    const Status s = c->engine.attach_surface(window, static_cast<u32>(width), static_cast<u32>(height));
    if (!s.ok()) {
        AUREA_LOG_ERROR("superficie recusada: %s", s.message().data());
        ANativeWindow_release(window);
        return JNI_FALSE;
    }
    release_window_locked(*c);
    c->window = window;
    return JNI_TRUE;
#endif
}

/// Volta só depois que a GPU largou a janela: o Android a destrói em seguida.
AUREA_JNI void AUREA_FN(nativeDetachSurface)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
    std::lock_guard<std::mutex> lock(c->surfaceMutex);
    c->engine.detach_surface();
    release_window_locked(*c);
}

AUREA_JNI void AUREA_FN(nativeResizeSurface)(JNIEnv*, jclass, jlong handle, jint width, jint height) {
    NativeContext* c = ctx_of(handle);
    if (!c || width <= 0 || height <= 0) return;
    // Mesmo lock do attach/detach: um surfaceChanged que chega enquanto a
    // janela está sendo solta/trocada não pode redimensionar uma superfície
    // que já não existe (Galaxy S24 FE: SIGSEGV no resize pela thread de render).
    std::lock_guard<std::mutex> lock(c->surfaceMutex);
    if (!c->window) return;
    // Publishes the latest size only; GPU work happens on the render thread.
    (void)c->engine.resize_surface(static_cast<u32>(width), static_cast<u32>(height));
}

// =============================================================================
// Comandos e estado
// =============================================================================
AUREA_JNI jint AUREA_FN(nativeSubmitCommands)(JNIEnv* env, jclass, jlong handle, jobject commandBuffer,
                                              jint count, jobject stringBlob, jint stringBlobSize) {
    NativeContext* c = ctx_of(handle);
    if (!c || count <= 0) return 0;
    const jlong need = static_cast<jlong>(count) * static_cast<jlong>(sizeof(Command));
    auto* commands = pod_buffer<const Command>(env, commandBuffer, need);
    if (!commands) {
        AUREA_LOG_ERROR("lote de comandos maior que o buffer (%d)", static_cast<int>(count));
        return 0;
    }
    const auto* blob = static_cast<const char*>(buffer_ptr(env, stringBlob));
    u32 blobSize = 0;
    if (blob && stringBlobSize > 0) {
        blobSize = static_cast<u32>(std::min<jlong>(stringBlobSize, buffer_capacity(env, stringBlob)));
    }
    const u32 accepted = c->engine.submit_commands(commands, static_cast<u32>(count), blob, blobSize);
    return static_cast<jint>(accepted);
}

AUREA_JNI jboolean AUREA_FN(nativeReadStatus)(JNIEnv* env, jclass, jlong handle, jobject out) {
    NativeContext* c = ctx_of(handle);
    auto* pod = pod_buffer<bridge::EngineStatusPOD>(env, out, sizeof(bridge::EngineStatusPOD));
    if (!c || !pod) return JNI_FALSE;
    c->engine.fill_status(*pod);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeReadTelemetry)(JNIEnv* env, jclass, jlong handle, jobject out) {
    NativeContext* c = ctx_of(handle);
    auto* pod = pod_buffer<bridge::TelemetryPOD>(env, out, sizeof(bridge::TelemetryPOD));
    if (!c || !pod) return JNI_FALSE;
    c->engine.fill_telemetry(*pod);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeReadPerf)(JNIEnv* env, jclass, jlong handle, jobject out) {
    NativeContext* c = ctx_of(handle);
    auto* pod = pod_buffer<bridge::PerfPOD>(env, out, sizeof(bridge::PerfPOD));
    if (!c || !pod) return JNI_FALSE;
    c->engine.fill_perf(*pod);
    return JNI_TRUE;
}

// =============================================================================
// Consultas
// =============================================================================
AUREA_JNI jint AUREA_FN(nativeQueryLayers)(JNIEnv* env, jclass, jlong handle, jobject rows, jint capacity,
                                           jobject blob, jint blobCapacity) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::LayerRow*>(buffer_ptr(env, rows));
    if (!c || !out) return 0;
    const u32 cap = row_capacity<bridge::LayerRow>(env, rows, capacity);
    const u32 blobCap = static_cast<u32>(std::min<jlong>(std::max(0, blobCapacity), buffer_capacity(env, blob)));
    return static_cast<jint>(c->engine.query_layers(out, cap, static_cast<char*>(buffer_ptr(env, blob)), blobCap));
}

AUREA_JNI jint AUREA_FN(nativeQueryTrackCurve)(JNIEnv* env, jclass, jlong handle, jlong layer,
                                                jint property, jint effect, jint param, jint from, jint to, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const jsize count = env->GetArrayLength(out);
    jfloat* values = env->GetFloatArrayElements(out, nullptr);
    if (!values) return 0;
    const u32 written = c->engine.query_track_curve(static_cast<u64>(layer), static_cast<u32>(property),
        static_cast<u32>(effect), static_cast<u32>(param), from, to, values, static_cast<u32>(count));
    env->ReleaseFloatArrayElements(out, values, 0);
    return static_cast<jint>(written);
}

AUREA_JNI jboolean AUREA_FN(nativeQueryKeyframeEasing)(JNIEnv* env, jclass, jlong handle, jlong layer,
                                                       jint property, jint effect, jint param, jint time, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 4) return JNI_FALSE;
    // [4] (se couber) = força da bézier, 1..3.
    f32 handles[5];
    u8 power = 1;
    if (!c->engine.query_keyframe_easing(static_cast<u64>(layer), static_cast<u32>(property),
                                        static_cast<u32>(effect), static_cast<u32>(param), time, handles, &power)) return JNI_FALSE;
    handles[4] = static_cast<f32>(power);
    env->SetFloatArrayRegion(out, 0, env->GetArrayLength(out) >= 5 ? 5 : 4, handles);
    return env->ExceptionCheck() ? JNI_FALSE : JNI_TRUE;
}

/// Curva livre do trecho (Engine::set_keyframe_free_ease): `points` =
/// [x, y, inX, inY, outX, outY] por ponto.
AUREA_JNI jboolean AUREA_FN(nativeSetKeyframeFreeEase)(JNIEnv* env, jclass, jlong handle, jlong layer, jint property,
                                                       jint effect, jint param, jint time, jfloatArray points, jboolean linkAxes) {
    NativeContext* c = ctx_of(handle);
    if (!c || !points) return JNI_FALSE;
    const jsize n = env->GetArrayLength(points);
    const u32 count = static_cast<u32>(n) / kFreeEaseFloats;
    if (count < 2 || count > kFreeEaseMaxPoints) return JNI_FALSE;
    std::vector<f32> v(static_cast<usize>(count) * kFreeEaseFloats);
    env->GetFloatArrayRegion(points, 0, static_cast<jsize>(v.size()), v.data());
    if (env->ExceptionCheck()) return JNI_FALSE;
    return c->engine.set_keyframe_free_ease(static_cast<u64>(layer), static_cast<u32>(property), static_cast<u32>(effect),
                                            static_cast<u32>(param), time, v.data(), count, linkAxes == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

/// Os pontos da curva livre do trecho; nulo = o trecho não é livre.
AUREA_JNI jfloatArray AUREA_FN(nativeQueryKeyframeFreeEase)(JNIEnv* env, jclass, jlong handle, jlong layer, jint property,
                                                            jint effect, jint param, jint time) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    f32 v[kFreeEaseMaxPoints * kFreeEaseFloats];
    const u32 n = c->engine.query_keyframe_free_ease(static_cast<u64>(layer), static_cast<u32>(property), static_cast<u32>(effect),
                                                     static_cast<u32>(param), time, v, kFreeEaseMaxPoints);
    if (n < 2) return nullptr;
    const jsize size = static_cast<jsize>(n * kFreeEaseFloats);
    jfloatArray out = env->NewFloatArray(size);
    if (out) env->SetFloatArrayRegion(out, 0, size, v);
    return out;
}

AUREA_JNI jint AUREA_FN(nativeQueryKeyframes)(JNIEnv* env, jclass, jlong handle, jlong layer, jobject rows,
                                              jint capacity) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::KeyframeRow*>(buffer_ptr(env, rows));
    if (!c || !out) return 0;
    return static_cast<jint>(c->engine.query_keyframes(static_cast<u64>(layer), out,
                                                       row_capacity<bridge::KeyframeRow>(env, rows, capacity)));
}

/// Devolve (camadas << 32) | total de keyframes; nada é escrito se não coube
/// (ver Engine::query_all_keyframes).
AUREA_JNI jlong AUREA_FN(nativeQueryAllKeyframes)(JNIEnv* env, jclass, jlong handle, jobject index,
                                                 jint layerCapacity, jobject rows, jint capacity) {
    NativeContext* c = ctx_of(handle);
    auto* idx = static_cast<bridge::KeyframeIndexRow*>(buffer_ptr(env, index));
    auto* out = static_cast<bridge::KeyframeRow*>(buffer_ptr(env, rows));
    if (!c || !idx || !out) return 0;
    u32 layers = 0;
    const u32 total = c->engine.query_all_keyframes(idx, row_capacity<bridge::KeyframeIndexRow>(env, index, layerCapacity),
                                                    out, row_capacity<bridge::KeyframeRow>(env, rows, capacity), &layers);
    return (static_cast<jlong>(layers) << 32) | static_cast<jlong>(total);
}

AUREA_JNI jint AUREA_FN(nativeQueryCurve)(JNIEnv* env, jclass, jlong handle, jlong layer, jint property,
                                          jint from, jint to, jfloatArray out, jint count) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || count <= 0) return 0;
    const jsize len = env->GetArrayLength(out);
    jfloat* values = env->GetFloatArrayElements(out, nullptr);
    if (!values) return 0;
    const u32 written = c->engine.query_curve(static_cast<u64>(layer), static_cast<u32>(property), from, to,
                                              reinterpret_cast<f32*>(values),
                                              static_cast<u32>(std::min<jint>(count, len)));
    env->ReleaseFloatArrayElements(out, values, 0);
    return static_cast<jint>(written);
}

AUREA_JNI jint AUREA_FN(nativeQueryEffectCatalog)(JNIEnv* env, jclass, jlong handle, jobject rows, jint capacity,
                                                  jobject blob) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::EffectCatalogRow*>(buffer_ptr(env, rows));
    auto* text = static_cast<char*>(buffer_ptr(env, blob));
    if (!c || !out || !text) return 0;
    return static_cast<jint>(c->engine.query_effect_catalog(
        out, row_capacity<bridge::EffectCatalogRow>(env, rows, capacity), text,
        static_cast<u32>(buffer_capacity(env, blob))));
}

// 1.1.5: o tamanho exato do catálogo (linhas e bytes de texto). O buffer fixo
// do app cortava os últimos do registro — os plugins.
AUREA_JNI void AUREA_FN(nativeEffectCatalogSize)(JNIEnv* env, jclass, jlong handle, jintArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 2) return;
    u32 rows = 0, bytes = 0;
    c->engine.effect_catalog_size(rows, bytes);
    const jint values[2] = {static_cast<jint>(rows), static_cast<jint>(bytes)};
    env->SetIntArrayRegion(out, 0, 2, values);
}

AUREA_JNI jint AUREA_FN(nativeQueryLayerEffects)(JNIEnv* env, jclass, jlong handle, jlong layer, jobject rows,
                                                 jint capacity, jobject blob) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::LayerEffectRow*>(buffer_ptr(env, rows));
    auto* text = static_cast<char*>(buffer_ptr(env, blob));
    if (!c || !out || !text) return 0;
    return static_cast<jint>(c->engine.query_layer_effects(
        static_cast<u64>(layer), out, row_capacity<bridge::LayerEffectRow>(env, rows, capacity), text,
        static_cast<u32>(buffer_capacity(env, blob))));
}

// 1.2.2: efeito ausente da pilha — 0 não está ausente, 1 efeito do Aurea (só
// Remover), 2 plugin não instalado (Remover ou Instalar). Engine::missing_effect_source.
AUREA_JNI jint AUREA_FN(nativeMissingEffectSource)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.missing_effect_source(static_cast<u64>(layer), static_cast<u32>(effectId))) : 0;
}

AUREA_JNI jint AUREA_FN(nativeQueryEffectParams)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId,
                                                 jobject rows, jint capacity, jobject blob) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::EffectParamRow*>(buffer_ptr(env, rows));
    auto* text = static_cast<char*>(buffer_ptr(env, blob));
    if (!c || !out || !text) return 0;
    return static_cast<jint>(c->engine.query_effect_params(
        static_cast<u64>(layer), static_cast<u32>(effectId), out,
        row_capacity<bridge::EffectParamRow>(env, rows, capacity), text,
        static_cast<u32>(buffer_capacity(env, blob))));
}

AUREA_JNI jint AUREA_FN(nativeQueryEffectCurve)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect,
    jint param, jint channel, jboolean samples, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || param < 0 || channel < 0) return 0;
    f32 values[256]{};
    const u32 capacity = static_cast<u32>(std::min<jsize>(env->GetArrayLength(out), 256));
    const u32 n = c->engine.query_effect_curve(static_cast<u64>(layer), static_cast<u32>(effect),
        static_cast<u32>(param), static_cast<u32>(channel), samples == JNI_TRUE, values, capacity);
    if (n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n), values);
    return static_cast<jint>(n);
}
AUREA_JNI jint AUREA_FN(nativeEditEffectCurve)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect,
    jint param, jint channel, jint action, jint point, jfloat x, jfloat y) {
    NativeContext* c = ctx_of(handle);
    if (!c || param < 0 || channel < 0 || action < 0 || point < 0) return -1;
    return c->engine.edit_effect_curve(static_cast<u64>(layer), static_cast<u32>(effect),
        static_cast<u32>(param), static_cast<u32>(channel), static_cast<u32>(action), static_cast<u32>(point), x, y);
}

AUREA_JNI jint AUREA_FN(nativeQueryEffectGradient)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint param, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || param < 0) return 0;
    f32 values[80]{};
    const u32 capacity = static_cast<u32>(std::min<jsize>(env->GetArrayLength(out), 80));
    const u32 n = c->engine.query_effect_gradient(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(param), values, capacity);
    if (n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n), values);
    return static_cast<jint>(n);
}
AUREA_JNI jboolean AUREA_FN(nativeSetEffectGradient)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint param, jfloatArray stops) {
    NativeContext* c = ctx_of(handle);
    if (!c || !stops || param < 0) return JNI_FALSE;
    f32 values[80]{};
    const jsize count = env->GetArrayLength(stops);
    if (count > 80) return JNI_FALSE;
    env->GetFloatArrayRegion(stops, 0, count, values);
    return c->engine.set_effect_gradient(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(param), values, static_cast<u32>(count)) ? JNI_TRUE : JNI_FALSE;
}

/// Abre/recolhe uma seção do painel de efeitos (ordinal 1..N). Apresentação: sem desfazer.
AUREA_JNI jboolean AUREA_FN(nativeSetEffectSectionOpen)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect,
                                                       jint section, jboolean open) {
    NativeContext* c = ctx_of(handle);
    if (!c || effect < 0 || section <= 0) return JNI_FALSE;
    return c->engine.set_effect_section_open(static_cast<u64>(layer), static_cast<u32>(effect),
                                             static_cast<u32>(section), open == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryEffectSpecs)(JNIEnv* env, jclass, jlong handle, jint typeId,
                                                jobject rows, jint capacity, jobject blob) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::EffectParamRow*>(buffer_ptr(env, rows));
    auto* text = static_cast<char*>(buffer_ptr(env, blob));
    if (!c || !out || !text) return 0;
    return static_cast<jint>(c->engine.query_effect_specs(
        static_cast<u32>(typeId), out, row_capacity<bridge::EffectParamRow>(env, rows, capacity), text,
        static_cast<u32>(buffer_capacity(env, blob))));
}

/// Composição atual: devolve o id; `out` = [largura, altura, fps, duração, r, g, b, a].
/// Medida do ÚLTIMO render fora da tela (o que a captura de quadro usa).
///
/// Existe porque fora do editor não há prévia viva e o `PerfPOD` sai todo zero —
/// mas a captura RENDERIZA de verdade, e é este o número que sobra. É ele que
/// separa "a CPU está presa" (`prepareMs`, `recordMs`) de "estamos esperando o
/// decoder" (`mediaWaitMs`) de "estamos esperando a GPU" (`gpuWaitMs`, `gpuMs`).
AUREA_JNI jboolean AUREA_FN(nativeReadOffscreenMeasure)(JNIEnv* env, jclass, jlong handle, jdoubleArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 20) return JNI_FALSE;
    const auto m = c->engine.last_offscreen_measure();
    const jdouble v[20] = {
        m.prepareMs, m.mediaWaitMs, static_cast<jdouble>(m.mediaAttempts), m.recordMs, m.submitMs,
        m.gpuWaitMs, m.gpuMs, m.gpuMeasured ? 1.0 : 0.0, static_cast<jdouble>(m.gpuPasses),
        static_cast<jdouble>(m.passesExecuted), static_cast<jdouble>(m.passesCulled),
        static_cast<jdouble>(m.drawCalls), static_cast<jdouble>(m.layersRendered),
        static_cast<jdouble>(m.draws3D), static_cast<jdouble>(m.triangles3D),
        static_cast<jdouble>(m.culled3D), static_cast<jdouble>(m.particles),
        static_cast<jdouble>(m.activeEffects), static_cast<jdouble>(m.transientBytes),
        static_cast<jdouble>(m.gpuUsedBytes)};
    env->SetDoubleArrayRegion(out, 0, 20, v);
    return JNI_TRUE;
}

/// Liga as timestamp queries do render fora da tela (só a medição usa).
AUREA_JNI jboolean AUREA_FN(nativeOffscreenTimers)(JNIEnv*, jclass, jlong handle, jboolean on) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    c->engine.set_offscreen_timers(on == JNI_TRUE);
    return JNI_TRUE;
}

// Use the authoritative double FPS and the shared frame round-trip correction.
AUREA_JNI jlong AUREA_FN(nativeFrameTimeNs)(JNIEnv*, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    u64 id = 0;
    u32 w = 0, h = 0;
    f64 fps = 0.0;
    i64 duration = 0;
    f32 background[4]{};
    if (!c->engine.query_composition(id, w, h, fps, duration, background)) return 0;
    return static_cast<jlong>(tick_at(FrameIndex{static_cast<i64>(frame)}, fps).value);
}

AUREA_JNI jlong AUREA_FN(nativeQueryComposition)(JNIEnv* env, jclass, jlong handle, jdoubleArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 8) return 0;
    u64 id = 0;
    u32 w = 0, h = 0;
    f64 fps = 0.0;
    i64 dur = 0;
    f32 bg[4]{};
    if (!c->engine.query_composition(id, w, h, fps, dur, bg)) return 0;
    const jdouble v[8] = {static_cast<jdouble>(w), static_cast<jdouble>(h), fps, static_cast<jdouble>(dur),
                          bg[0], bg[1], bg[2], bg[3]};
    env->SetDoubleArrayRegion(out, 0, 8, v);
    if (env->GetArrayLength(out) >= 10) {
        u32 capLong = 0, capShort = 0;
        c->engine.composition_size_cap(capLong, capShort);
        const jdouble cap[2] = {static_cast<jdouble>(capLong), static_cast<jdouble>(capShort)};
        env->SetDoubleArrayRegion(out, 8, 2, cap);
    }
    return static_cast<jlong>(id);
}

AUREA_JNI jboolean AUREA_FN(nativeQueryLayerDetail)(JNIEnv* env, jclass, jlong handle, jlong layer, jobject out) {
    NativeContext* c = ctx_of(handle);
    auto* pod = pod_buffer<bridge::LayerDetailPOD>(env, out, sizeof(bridge::LayerDetailPOD));
    if (!c || !pod) return JNI_FALSE;
    return c->engine.query_layer_detail(static_cast<u64>(layer), *pod) ? JNI_TRUE : JNI_FALSE;
}

// 18/12/2026 (otimização geral): toque no palco, detalhes em lote e keyframes
// por revisão — uma travessia de JNI e um lock em vez de uma por camada.
AUREA_JNI jlong AUREA_FN(nativeHitTestLayers)(JNIEnv* env, jclass, jlong handle, jfloat x, jfloat y, jfloat slack,
                                              jfloat fallbackSlack, jint frame, jint flags, jlongArray only) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    std::vector<u64> ids;
    if (only) {
        const jsize n = env->GetArrayLength(only);
        ids.resize(static_cast<usize>(n));
        if (n > 0) env->GetLongArrayRegion(only, 0, n, reinterpret_cast<jlong*>(ids.data()));
    }
    return static_cast<jlong>(c->engine.hit_test_layers(x, y, slack, fallbackSlack, frame, static_cast<u32>(flags),
                                                        only ? ids.data() : nullptr, static_cast<u32>(ids.size())));
}

/// `out` recebe um LayerDetailPOD por id, em sequência; devolve quantos existiam.
AUREA_JNI jint AUREA_FN(nativeQueryLayerDetails)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jobject out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !ids) return 0;
    const jsize n = env->GetArrayLength(ids);
    if (n <= 0) return 0;
    auto* pods = pod_buffer<bridge::LayerDetailPOD>(env, out, static_cast<jlong>(n) * static_cast<jlong>(sizeof(bridge::LayerDetailPOD)));
    if (!pods) return 0;
    std::vector<u64> list(static_cast<usize>(n));
    env->GetLongArrayRegion(ids, 0, n, reinterpret_cast<jlong*>(list.data()));
    return static_cast<jint>(c->engine.query_layer_details(list.data(), static_cast<u32>(n), pods));
}

AUREA_JNI jlong AUREA_FN(nativeKeyframesRevision)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.keyframes_revision()) : 0;
}

AUREA_JNI jlong AUREA_FN(nativeContentRevision)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.content_revision()) : 0;
}

/// Devolve o total de linhas que vêm; `outInfo[0]` = revisão atual, `outInfo[1]` = camadas
/// (ver Engine::query_keyframes_since).
AUREA_JNI jint AUREA_FN(nativeQueryKeyframesSince)(JNIEnv* env, jclass, jlong handle, jlong since, jobject index,
                                                   jint layerCapacity, jobject rows, jint capacity, jlongArray outInfo) {
    NativeContext* c = ctx_of(handle);
    auto* idx = static_cast<bridge::KeyframeIndexRow*>(buffer_ptr(env, index));
    auto* out = static_cast<bridge::KeyframeRow*>(buffer_ptr(env, rows));
    if (!c || !idx || !out || !outInfo || env->GetArrayLength(outInfo) < 2) return 0;
    u32 layers = 0;
    u64 revision = 0;
    const u32 total = c->engine.query_keyframes_since(static_cast<u64>(since), idx,
        row_capacity<bridge::KeyframeIndexRow>(env, index, layerCapacity),
        out, row_capacity<bridge::KeyframeRow>(env, rows, capacity), &layers, &revision);
    const jlong info[2] = {static_cast<jlong>(revision), static_cast<jlong>(layers)};
    env->SetLongArrayRegion(outInfo, 0, 2, info);
    return static_cast<jint>(std::min<u32>(total, 0x7FFFFFFFu));
}

/// Miniatura RGBA8 em `out`; devolve os bytes (0 = ainda na fila). A largura
/// vai em `outWidth[0]`.
AUREA_JNI jint AUREA_FN(nativeQueryThumbnail)(JNIEnv* env, jclass, jlong handle, jlong layer, jint frame,
                                              jint height, jobject out, jintArray outWidth) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || height <= 0) return 0;
    u32 width = 0;
    const u32 bytes = c->engine.query_thumbnail(static_cast<u64>(layer), frame, static_cast<u32>(height), dst,
                                                static_cast<u32>(buffer_capacity(env, out)), &width);
    if (bytes && outWidth && env->GetArrayLength(outWidth) > 0) {
        const jint w = static_cast<jint>(width);
        env->SetIntArrayRegion(outWidth, 0, 1, &w);
    }
    return static_cast<jint>(bytes);
}

static jint capture_frame(JNIEnv* env, jlong handle, jint maxDim, jobject out, jintArray outSize, bool preview) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || maxDim <= 0) return 0;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const Status captured = preview
        ? c->engine.capture_preview_frame_rgba(static_cast<u32>(maxDim), rgba, w, h)
        : c->engine.capture_frame_rgba(static_cast<u32>(maxDim), rgba, w, h);
    if (!captured.ok()) {
        const std::string_view detail = captured.detail();
        AUREA_LOG_WARN("captura do projeto falhou (%u): %s detail=%.*s", static_cast<u32>(captured.code()), captured.message().data(),
            static_cast<int>(detail.size()), detail.empty() ? "" : detail.data());
        return 0;
    }
    if (static_cast<jlong>(rgba.size()) > buffer_capacity(env, out)) return 0;
    std::memcpy(dst, rgba.data(), rgba.size());
    if (outSize && env->GetArrayLength(outSize) >= 2) {
        const jint wh[2] = {static_cast<jint>(w), static_cast<jint>(h)};
        env->SetIntArrayRegion(outSize, 0, 2, wh);
    }
    return static_cast<jint>(rgba.size());
}

/// Frame exato do playhead em RGBA8 sRGB; largura/altura em `outSize[0..1]`.
AUREA_JNI jint AUREA_FN(nativeCaptureFrame)(JNIEnv* env, jclass, jlong handle, jint maxDim, jobject out,
                                            jintArray outSize) {
    return capture_frame(env, handle, maxDim, out, outSize, false);
}

/// Capa da Home: usa a escala e as políticas de qualidade da prévia.
AUREA_JNI jint AUREA_FN(nativeCapturePreviewFrame)(JNIEnv* env, jclass, jlong handle, jint maxDim, jobject out,
                                                   jintArray outSize) {
    return capture_frame(env, handle, maxDim, out, outSize, true);
}

/// Conta-gotas (0.4.5): o quadro da prévia com o efeito `effectId` da camada
/// `layer` desligado só nesta captura (layer 0 = a prévia comum). Sem desfazer.
AUREA_JNI jint AUREA_FN(nativeCaptureEyedropperFrame)(JNIEnv* env, jclass, jlong handle, jint maxDim, jlong layer,
                                                      jint effectId, jobject out, jintArray outSize) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || maxDim <= 0) return 0;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const u32 effect = effectId < 0 ? kInvalidIndex : static_cast<u32>(effectId);
    const Status captured = c->engine.capture_eyedropper_frame_rgba(static_cast<u32>(maxDim), static_cast<u64>(layer),
                                                                   effect, rgba, w, h);
    if (!captured.ok()) {
        AUREA_LOG_WARN("captura do conta-gotas falhou (%u): %s", static_cast<u32>(captured.code()), captured.message().data());
        return 0;
    }
    if (static_cast<jlong>(rgba.size()) > buffer_capacity(env, out)) return 0;
    std::memcpy(dst, rgba.data(), rgba.size());
    if (outSize && env->GetArrayLength(outSize) >= 2) {
        const jint wh[2] = {static_cast<jint>(w), static_cast<jint>(h)};
        env->SetIntArrayRegion(outSize, 0, 2, wh);
    }
    return static_cast<jint>(rgba.size());
}

/// Conta-gotas (0.4.5): a cor sRGB (alfa reto) do ponto (x, y) px da composição.
AUREA_JNI jboolean AUREA_FN(nativeSampleCompositionColor)(JNIEnv* env, jclass, jlong handle, jfloat x, jfloat y,
                                                          jlong layer, jint effectId, jfloatArray outRgba) {
    NativeContext* c = ctx_of(handle);
    if (!c || !outRgba || env->GetArrayLength(outRgba) < 4) return JNI_FALSE;
    f32 rgba[4] = {};
    const u32 effect = effectId < 0 ? kInvalidIndex : static_cast<u32>(effectId);
    if (!c->engine.sample_composition_color(x, y, static_cast<u64>(layer), effect, rgba).ok()) return JNI_FALSE;
    env->SetFloatArrayRegion(outRgba, 0, 4, rgba);
    return JNI_TRUE;
}

/// A prévia de um efeito em RGBA8 sRGB; `outSize` recebe largura/altura.
AUREA_JNI jboolean AUREA_FN(nativeRenderEffectPreview)(JNIEnv* env, jclass, jlong handle, jint typeId,
                                                       jint width, jint height, jobject out,
                                                       jintArray outSize) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || width <= 0 || height <= 0) return JNI_FALSE;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    if (!c->engine.render_effect_preview(static_cast<u32>(typeId), static_cast<u32>(width),
                                         static_cast<u32>(height), rgba, w, h).ok()) {
        return JNI_FALSE;
    }
    if (rgba.empty() || static_cast<jlong>(rgba.size()) > buffer_capacity(env, out)) return JNI_FALSE;
    std::memcpy(dst, rgba.data(), rgba.size());
    if (outSize && env->GetArrayLength(outSize) >= 2) {
        const jint wh[2] = {static_cast<jint>(w), static_cast<jint>(h)};
        env->SetIntArrayRegion(outSize, 0, 2, wh);
    }
    return JNI_TRUE;
}

/// A prévia ANIMADA de um efeito: `frames` quadros RGBA8 sRGB concatenados em
/// `out`; `outSize` recebe largura, altura e número de quadros. Devolve 0 (ok)
/// ou o código Errc cru (32 = Busy: o preview do editor está com a GPU).
AUREA_JNI jint AUREA_FN(nativeRenderEffectPreviewSequence)(JNIEnv* env, jclass, jlong handle, jint typeId,
                                                           jint width, jint height, jint frames, jint scene,
                                                           jobject out, jintArray outSize) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || width <= 0 || height <= 0 || frames <= 0 || scene < 0)
        return static_cast<jint>(Errc::InvalidArgument);
    std::vector<u8> rgba;
    u32 w = 0, h = 0, n = 0;
    const Status s = c->engine.render_effect_preview_sequence(static_cast<u32>(typeId), static_cast<u32>(width),
                                                              static_cast<u32>(height), static_cast<u32>(frames),
                                                              static_cast<u32>(scene), rgba, w, h, n);
    if (!s.ok()) return static_cast<jint>(s.code());
    if (rgba.empty() || static_cast<jlong>(rgba.size()) > buffer_capacity(env, out))
        return static_cast<jint>(Errc::OutOfRange);
    std::memcpy(dst, rgba.data(), rgba.size());
    if (outSize && env->GetArrayLength(outSize) >= 3) {
        const jint whn[3] = {static_cast<jint>(w), static_cast<jint>(h), static_cast<jint>(n)};
        env->SetIntArrayRegion(outSize, 0, 3, whn);
    }
    return 0;
}

AUREA_JNI void AUREA_FN(nativeSetSelection)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
    const jsize count = ids ? env->GetArrayLength(ids) : 0;
    if (count == 0) {
        c->engine.clear_selection();
        return;
    }
    jlong* raw = env->GetLongArrayElements(ids, nullptr);
    if (!raw) return;
    static_assert(sizeof(jlong) == sizeof(u64));
    c->engine.set_selection(reinterpret_cast<const u64*>(raw), static_cast<u32>(count));
    env->ReleaseLongArrayElements(ids, raw, JNI_ABORT);
    c->engine.request_render();
}

AUREA_JNI void AUREA_FN(nativeClearSelection)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.clear_selection();
}

// =============================================================================
// Importação
// =============================================================================
/// Devolve o id da layer criada (≥ 0) ou `-Errc` em caso de falha.
AUREA_JNI jlong AUREA_FN(nativeImportVideo)(JNIEnv* env, jclass, jlong handle, jstring source, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    VideoImport request;
    request.sourcePath = to_string(env, source);
    request.displayName = to_string(env, name);
    const Result<u64> r = c->engine.import_video(request);
    if (!r.ok()) {
        AUREA_LOG_ERROR("importacao de video falhou: %s", r.status().message().data());
        return -static_cast<jlong>(r.status().code());
    }
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeImportAudio)(JNIEnv* env, jclass, jlong handle, jstring source, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    VideoImport request;
    request.sourcePath = to_string(env, source);
    request.displayName = to_string(env, name);
    const Result<u64> r = c->engine.import_audio(request);
    if (!r.ok()) {
        AUREA_LOG_ERROR("importacao de audio falhou: %s", r.status().message().data());
        return -static_cast<jlong>(r.status().code());
    }
    return static_cast<jlong>(*r);
}

/// 1.0.2: vídeo cujo arquivo é um TRECHO do original (nativeImportTrimmedMedia):
/// `windowStartUs` = onde o trecho começa na régua do original. Id ou −Errc.
AUREA_JNI jlong AUREA_FN(nativeImportVideoWindow)(JNIEnv* env, jclass, jlong handle, jstring source, jstring name,
                                                  jlong windowStartUs, jstring originRef) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    VideoImport request;
    request.sourcePath = to_string(env, source);
    request.displayName = to_string(env, name);
    request.windowStartUs = std::max<jlong>(0, windowStartUs);
    request.originRef = to_string(env, originRef);
    const Result<u64> r = c->engine.import_video(request);
    if (!r.ok()) {
        AUREA_LOG_ERROR("importacao do trecho de video falhou: %s", r.status().message().data());
        return -static_cast<jlong>(r.status().code());
    }
    return static_cast<jlong>(*r);
}

/// 1.0.2 "importar só o trecho cortado" (media/MediaCut.hpp): remuxa o trecho
/// [inUs, outUs] (com folga) de `source` ("/proc/self/fd/N" de um descritor
/// que o Kotlin mantém aberto) para `directory`, reaproveitando um trecho do
/// mesmo `originRef` que já cubra o corte. Devolve
/// [caminho, início da janela µs, fim µs, bytes, bytes da fonte, reaproveitado 0/1]
/// ou [""] + código do erro (o app copia o arquivo inteiro, como antes).
AUREA_JNI jobjectArray AUREA_FN(nativeImportTrimmedMedia)(JNIEnv* env, jclass, jstring source, jstring directory,
                                                          jstring originRef, jstring extension, jlong inUs, jlong outUs) {
    TrimmedImportRequest request;
    request.source = to_string(env, source);
    request.directory = to_string(env, directory);
    request.originRef = to_string(env, originRef);
    request.extension = to_string(env, extension);
    request.inUs = inUs;
    request.outUs = outUs;
    TrimmedImportResult result;
    const Status s = import_trimmed_media(request, result);
    std::vector<std::string> fields;
    if (s.ok()) {
        fields = {result.path, std::to_string(result.windowStartUs), std::to_string(result.windowEndUs),
                  std::to_string(result.bytes), std::to_string(result.sourceBytes), result.reused ? "1" : "0"};
    } else {
        AUREA_LOG_INFO("trecho nao cortado (%d): %.*s", s.raw(), static_cast<int>(s.detail().size()), s.detail().data());
        fields = {std::string{}, std::to_string(s.raw())};
    }
    jclass stringClass = env->FindClass("java/lang/String");
    if (!stringClass) return nullptr;
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(fields.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(fields.size()); ++i) {
        jstring v = utf_string(env, fields[static_cast<usize>(i)].c_str());
        if (!v) return nullptr;
        env->SetObjectArrayElement(out, i, v);
        env->DeleteLocalRef(v);
    }
    return out;
}

// --- Sequência de imagens (ImageSequence.hpp) --------------------------------
// O Kotlin copia os arquivos de `content://` para o armazenamento do app e
// passa os caminhos ABSOLUTOS: os quadros, um quadro só (o motor acha os
// irmãos), a pasta, ou um .zip.
namespace {
std::vector<std::string> jni_string_list(JNIEnv* env, jobjectArray items) {
    std::vector<std::string> out;
    if (!items) return out;
    const jsize n = env->GetArrayLength(items);
    out.reserve(static_cast<usize>(std::max<jsize>(0, n)));
    for (jsize i = 0; i < n; ++i) {
        auto* s = static_cast<jstring>(env->GetObjectArrayElement(items, i));
        out.push_back(to_string(env, s));
        if (s) env->DeleteLocalRef(s);
    }
    return out;
}

std::string json_string(const std::string& s) {
    std::string out = "\"";
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') { out += '\\'; out += ch; }
        else if (c < 0x20) { char u[8]; std::snprintf(u, sizeof(u), "\\u%04x", c); out += u; }
        else out += ch;
    }
    return out + "\"";
}

/// {"ok":true,"directory":…,"pattern":…,…} ou {"ok":false,"error":<Errc>,"detail":…}.
std::string image_sequence_probe_json(const Result<ImageSequenceProbe>& r) {
    if (!r.ok()) {
        return "{\"ok\":false,\"error\":" + std::to_string(static_cast<int>(r.status().code())) + ",\"detail\":"
             + json_string(std::string(r.status().detail())) + "}";
    }
    const ImageSequenceProbe& p = *r;
    char fps[48];
    std::snprintf(fps, sizeof(fps), "%.10g", p.suggestedFps);
    std::string missing = "[";
    for (usize i = 0; i < p.missing.size(); ++i) missing += (i ? "," : "") + std::to_string(p.missing[i]);
    missing += "]";
    return "{\"ok\":true,\"directory\":" + json_string(p.directory) + ",\"prefix\":" + json_string(p.prefix)
         + ",\"suffix\":" + json_string(p.suffix) + ",\"pattern\":" + json_string(p.pattern)
         + ",\"firstFile\":" + json_string(p.firstFile) + ",\"format\":" + json_string(p.format)
         + ",\"padding\":" + std::to_string(p.padding) + ",\"first\":" + std::to_string(p.first)
         + ",\"last\":" + std::to_string(p.last) + ",\"frameCount\":" + std::to_string(p.frameCount)
         + ",\"presentCount\":" + std::to_string(p.presentCount) + ",\"missingCount\":" + std::to_string(p.missingCount)
         + ",\"missing\":" + missing + ",\"width\":" + std::to_string(p.width) + ",\"height\":" + std::to_string(p.height)
         + ",\"channels\":" + std::to_string(p.channels) + ",\"bitDepth\":" + std::to_string(p.bitDepth)
         + ",\"hasAlpha\":" + (p.hasAlpha ? "true" : "false") + ",\"linear\":" + (p.linear ? "true" : "false")
         + ",\"suggestedFps\":" + fps + ",\"suggestedAlphaMode\":" + std::to_string(static_cast<int>(p.suggestedAlpha))
         + ",\"suggestedColorMode\":" + std::to_string(static_cast<int>(p.suggestedColor))
         + ",\"candidates\":" + std::to_string(p.candidates) + ",\"fromArchive\":" + (p.fromArchive ? "true" : "false")
         + ",\"totalBytes\":" + std::to_string(p.totalBytes) + "}";
}
} // namespace

/// Sondagem da sequência: o JSON acima (null só sem motor). Pode extrair um
/// .zip: chamar fora da thread da UI.
AUREA_JNI jstring AUREA_FN(nativeProbeImageSequence)(JNIEnv* env, jclass, jlong handle, jobjectArray absolutePaths) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const std::string json = image_sequence_probe_json(c->engine.probe_image_sequence(jni_string_list(env, absolutePaths)));
    return utf_string(env, json.c_str());
}

/// Importa a sequência como clipe. `fps` 0 = o sugerido; `alphaMode` 0 auto,
/// 1 reto, 2 pré-multiplicado, 3 ignorar; `colorMode` 0 auto, 1 sRGB, 2 linear.
/// Devolve o id da camada (≥ 0) ou `-Errc`.
AUREA_JNI jlong AUREA_FN(nativeImportImageSequence)(JNIEnv* env, jclass, jlong handle, jobjectArray absolutePaths,
                                                    jdouble fps, jint alphaMode, jint colorMode) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    ImageSequenceImport request;
    request.paths = jni_string_list(env, absolutePaths);
    request.fps = fps;
    request.alpha = alphaMode >= 0 && alphaMode <= 3 ? static_cast<SequenceAlphaMode>(alphaMode) : SequenceAlphaMode::Auto;
    request.color = colorMode >= 0 && colorMode <= 2 ? static_cast<SequenceColorMode>(colorMode) : SequenceColorMode::Auto;
    const Result<u64> r = c->engine.import_image_sequence(request);
    if (!r.ok()) {
        AUREA_LOG_ERROR("importacao de sequencia falhou: %s", r.status().message().data());
        return -static_cast<jlong>(r.status().code());
    }
    return static_cast<jlong>(*r);
}

/// Waveform: `count` baldes u8 em `out` (buffer direto). Devolve os escritos (0 = sem som).
AUREA_JNI jint AUREA_FN(nativeQueryWaveform)(JNIEnv* env, jclass, jlong handle, jlong layerId, jdouble startFrame,
                                             jdouble framesPerBucket, jint count, jobject out) {
    NativeContext* c = ctx_of(handle);
    if (!c || count <= 0) return 0;
    auto* dst = pod_buffer<u8>(env, out, count);
    if (!dst) return 0;
    return static_cast<jint>(c->engine.query_waveform(static_cast<u64>(layerId), startFrame, framesPerBucket,
                                                      static_cast<u32>(count), dst));
}

AUREA_JNI jlong AUREA_FN(nativeFreezeFrame)(JNIEnv*, jclass, jlong handle, jlong layerId, jint frame, jint holdFrames) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.freeze_frame(static_cast<u64>(layerId), frame, holdFrames);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeAddShape)(JNIEnv*, jclass, jlong handle, jint preset) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.add_shape(static_cast<u32>(std::max(0, preset)));
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeAddText)(JNIEnv* env, jclass, jlong handle, jstring content) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const std::string s = to_string(env, content);
    const Result<u64> r = c->engine.add_text(s.c_str());
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

/// Texto da camada: devolve o conteúdo e preenche `out` (10 floats): tamanho,
/// cor RGBA (sRGB), contorno, cor do contorno RGBA... na ordem de TextDetail.kt.
AUREA_JNI jstring AUREA_FN(nativeQueryText)(JNIEnv* env, jclass, jlong handle, jlong layerId, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    TextData t;
    if (!c->engine.query_text(static_cast<u64>(layerId), t)) return nullptr;
    if (out && env->GetArrayLength(out) >= 13) {
        const jfloat v[13] = {t.size, t.color.x, t.color.y, t.color.z, t.color.w, t.strokeWidth,
                              t.strokeColor.x, t.strokeColor.y, t.strokeColor.z, t.strokeColor.w,
                              static_cast<jfloat>(t.alignment), t.lineHeight, t.tracking};
        env->SetFloatArrayRegion(out, 0, 13, v);
    }
    return utf_string(env, t.content.c_str());
}

namespace {
std::vector<u64> jlongs(JNIEnv* env, jlongArray ids) {
    std::vector<u64> v;
    if (!ids) return v;
    v.resize(static_cast<usize>(env->GetArrayLength(ids)));
    if (!v.empty()) env->GetLongArrayRegion(ids, 0, static_cast<jsize>(v.size()), reinterpret_cast<jlong*>(v.data()));
    return v;
}
} // namespace

AUREA_JNI jint AUREA_FN(nativeCopyLayers)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.copy_layers(v.data(), static_cast<u32>(v.size()))) : 0;
}

AUREA_JNI jint AUREA_FN(nativePasteLayers)(JNIEnv*, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.paste_layers(frame)) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeCopyStyle)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.copy_style(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativePasteStyle)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.paste_style(v.data(), static_cast<u32>(v.size()))) : 0;
}

AUREA_JNI jint AUREA_FN(nativeCopyEffects)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.copy_effects(static_cast<u64>(layer),static_cast<u32>(effect))) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeCopyTransform)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.copy_transform(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativePasteTransform)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    const auto values = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.paste_transform(values.data(), static_cast<u32>(values.size()))) : 0;
}

AUREA_JNI jint AUREA_FN(nativePasteEffects)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.paste_effects(v.data(), static_cast<u32>(v.size()))) : 0;
}

// Omega efeitos (área 07, P0-1): duplicar e colar configurações do efeito.
AUREA_JNI jint AUREA_FN(nativeDuplicateEffect)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    if (!c || effect < 0) return -1;
    const u32 id = c->engine.duplicate_effect(static_cast<u64>(layer), static_cast<u32>(effect));
    return id == kInvalidIndex ? -1 : static_cast<jint>(id);
}

AUREA_JNI jboolean AUREA_FN(nativePasteEffectSettings)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && c->engine.paste_effect_settings(static_cast<u64>(layer), static_cast<u32>(effect))
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeClipboardEffectType)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.clipboard_effect_type()) : 0;
}

AUREA_JNI jint AUREA_FN(nativeCopyKeyframes)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.copy_keyframes(static_cast<u64>(layer), frame)) : 0;
}

AUREA_JNI jint AUREA_FN(nativeKeyframeSelection)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray references, jint action, jint delta) {
    NativeContext* c = ctx_of(handle);
    if (!c || !references || action < 0 || action > 2) return 0;
    const jsize length = env->GetArrayLength(references);
    if (length <= 0 || length % 4 != 0 || length > 16384 * 4) return 0;
    std::vector<jlong> packed(length);
    env->GetLongArrayRegion(references, 0, length, packed.data());
    std::vector<i64> refs(packed.begin(), packed.end());
    return action == 0 ? c->engine.copy_keyframe_selection(static_cast<u64>(layer), refs.data(), length / 4)
        : c->engine.edit_keyframe_selection(static_cast<u64>(layer), refs.data(), length / 4, delta, action == 2);
}

AUREA_JNI jint AUREA_FN(nativePasteKeyframes)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jlong frame) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.paste_keyframes(v.data(), static_cast<u32>(v.size()), frame)) : 0;
}

AUREA_JNI jint AUREA_FN(nativeCopyAnimation)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.copy_animation(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jint AUREA_FN(nativeOptimizeKeyframes)(JNIEnv*, jclass, jlong handle, jlong layer, jint property, jfloat tolerance) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.optimize_keyframes(static_cast<u64>(layer), property, tolerance)) : 0;
}

AUREA_JNI jint AUREA_FN(nativeClipboardState)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.clipboard_state()) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryGizmo)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloat length, jfloatArray out, jboolean localSpace) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 8) return JNI_FALSE;
    f32 v[8];
    if (!c->engine.query_gizmo(static_cast<u64>(layer), length, v, localSpace == JNI_TRUE)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 8, v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryTrackball)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    constexpr jsize n = static_cast<jsize>(aurea::trackball::kQueryFloats);
    if (!c || !out || env->GetArrayLength(out) < n) return JNI_FALSE;
    f32 v[aurea::trackball::kQueryFloats]{};
    if (!c->engine.query_trackball(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, n, v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativePreviewGestureBasis)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    auto* c = ctx_of(handle); f32 values[13]{};
    if (!c || !out || env->GetArrayLength(out) < 13 || !c->engine.query_preview_gesture_basis(static_cast<u64>(layer), values)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 13, values); return JNI_TRUE;
}
AUREA_JNI jboolean AUREA_FN(nativePivotDragBasis)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    auto* c = ctx_of(handle);
    constexpr jsize count = static_cast<jsize>(Engine::kPivotDragFloats);
    f32 values[count]{};
    if (!c || !out || env->GetArrayLength(out) < count || !c->engine.query_pivot_drag_basis(static_cast<u64>(layer), values)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, count, values);
    return JNI_TRUE;
}
AUREA_JNI jfloatArray AUREA_FN(previewGestureValue)(JNIEnv* env, jclass, jfloatArray basis, jfloat dx, jfloat dy, jboolean rotate) {
    if (!basis || env->GetArrayLength(basis) != 13) return env->NewFloatArray(0);
    f32 values[13]{}; env->GetFloatArrayRegion(basis, 0, 13, values);
    const auto v = aurea::preview_gesture_value(values, dx, dy, rotate == JNI_TRUE);
    const f32 out[]{v.x,v.y,v.z}; auto result = env->NewFloatArray(3);
    if (result) env->SetFloatArrayRegion(result,0,3,out); return result;
}
AUREA_JNI jboolean AUREA_FN(nativeGizmoMoveLocal)(JNIEnv* env, jclass, jlong handle, jlong layer, jint axis, jfloat amount, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 3) return JNI_FALSE;
    f32 v[3];
    if (!c->engine.gizmo_move_local(static_cast<u64>(layer), static_cast<u32>(axis), amount, v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 3, v);
    return JNI_TRUE;
}

AUREA_JNI jlong AUREA_FN(nativeImportHdri)(JNIEnv* env, jclass, jlong handle, jstring path,
                                           jlong objectLayer, jboolean showAsBackground) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return -static_cast<jlong>(Errc::InvalidState);
    const char* p = utf_chars(env, path);
    if (!p) return -static_cast<jlong>(Errc::OutOfMemory);
    const Result<u64> r = c->engine.import_hdri(p, static_cast<u64>(objectLayer), showAsBackground == JNI_TRUE);
    utf_release(env, path, p);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jboolean AUREA_FN(nativeClearHdri)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.clear_hdri() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetEnvironmentBackground)(JNIEnv*, jclass, jlong handle, jboolean visible) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_environment_background(visible == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeSetEnvironment)(JNIEnv*, jclass, jlong handle, jfloat intensity, jfloat rotation) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_environment_params(intensity, rotation) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeSetEnvironmentBackgroundRange)(JNIEnv*, jclass, jlong handle, jlong start, jlong end) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_environment_background_range(start, end) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryEnvironment)(JNIEnv* env, jclass, jlong handle, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 3) return JNI_FALSE;
    f32 v[3];
    if (!c->engine.query_environment(v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 3, v);
    if (env->GetArrayLength(out) >= 4) { const f32 visible = c->engine.environment_background() ? 1.f : 0.f; env->SetFloatArrayRegion(out, 3, 1, &visible); }
    if (env->GetArrayLength(out) >= 6) {
        const f32 range[2]{static_cast<f32>(c->engine.environment_background_start()), static_cast<f32>(c->engine.environment_background_end())};
        env->SetFloatArrayRegion(out, 4, 2, range);
    }
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetObjectEnvironment)(JNIEnv*, jclass, jlong handle, jlong layer, jint source,
                                                        jlong hdri, jfloat intensity, jfloat rotation, jfloat exposure) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_object_environment(static_cast<u64>(layer), static_cast<u32>(source),
                                                 static_cast<u64>(hdri), intensity, rotation, exposure)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryObjectEnvironment)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 5) return JNI_FALSE;
    f32 v[5];
    if (!c->engine.query_object_environment(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 5, v);
    return JNI_TRUE;
}

/// O asset (ou a chave do estúdio) do ambiente do objeto, exato — o [1] do
/// float acima perde os bits altos (v76: painel 3D › Luz e sombra).
AUREA_JNI jlong AUREA_FN(nativeObjectEnvironmentAsset)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    f32 v[5];
    u64 asset = 0;
    if (!c || !c->engine.query_object_environment(static_cast<u64>(layer), v, &asset)) return 0;
    return static_cast<jlong>(asset);
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryMaterials)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    const u32 count = c ? std::min<u32>(4096, c->engine.query_materials(static_cast<u64>(layer), nullptr, 0)) : 0;
    std::vector<f32> values(static_cast<usize>(count) * 8);
    const u32 written = count ? std::min(count, c->engine.query_materials(static_cast<u64>(layer), values.data(), count)) : 0;
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(written * 8));
    if (out && written) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(written * 8), values.data());
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaterialParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint material, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_material_param(static_cast<u64>(layer), static_cast<u32>(material), static_cast<u32>(param), value).ok()
        ? JNI_TRUE : JNI_FALSE;
}

/// Desagrupar: nulo = feito; senão o motivo da recusa (frase para a UI).
AUREA_JNI jstring AUREA_FN(nativeUngroupPrecomp)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "motor indisponivel");
    std::string why;
    const Result<u32> r = c->engine.ungroup_precomp(static_cast<u64>(layer), &why);
    if (r.ok()) return nullptr;
    return utf_string(env, why.empty() ? "nao deu para desagrupar" : why.c_str());
}

// Bug #6: vários grupos num passo de desfazer. null = todos desfeitos; senão o
// motivo da 1ª recusa (os outros grupos foram desfeitos mesmo assim, se deu).
// 1.1.5 ("Desfazer pré-composição"): `effectsToAdjustment` = a pessoa confirmou
// levar os efeitos do grupo para uma camada de ajuste (Engine::kUngroupEffectsReason).
AUREA_JNI jstring AUREA_FN(nativeUngroupPrecomps)(JNIEnv* env, jclass, jlong handle, jlongArray ids,
                                                  jboolean effectsToAdjustment) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "motor indisponivel");
    const auto v = jlongs(env, ids);
    std::string why;
    const Result<u32> r = c->engine.ungroup_precomps(v.data(), static_cast<u32>(v.size()), &why,
                                                     effectsToAdjustment == JNI_TRUE);
    if (r.ok() && why.empty()) return nullptr;
    return utf_string(env, why.empty() ? "nao deu para desagrupar" : why.c_str());
}

AUREA_JNI jlong AUREA_FN(nativePrecompose)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto v = jlongs(env, ids);
    const Result<u64> r = c->engine.precompose(v.data(), static_cast<u32>(v.size()));
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeGroupAndMask)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jboolean exclude, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto v = jlongs(env, ids);
    const char* label = name ? utf_chars(env, name) : nullptr;
    const Result<u64> r = c->engine.group_and_mask(v.data(), static_cast<u32>(v.size()), exclude == JNI_TRUE, label);
    if (label) utf_release(env, name, label);
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

AUREA_JNI jboolean AUREA_FN(nativeCanGroupAndMask)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    const auto v = jlongs(env, ids);
    return c->engine.can_group_and_mask(v.data(), static_cast<u32>(v.size())) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryKeyframeNavigation)(JNIEnv* env, jclass, jlong handle, jlong layer,
        jint property, jint effect, jint param, jlong frame, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 7) return JNI_FALSE;
    Engine::KeyframeNavigation navigation{};
    if (!c->engine.query_keyframe_navigation(static_cast<u64>(layer), static_cast<u32>(property),
            static_cast<u32>(effect), static_cast<u32>(param), static_cast<i64>(frame), navigation)) return JNI_FALSE;
    const jlong values[7] = {static_cast<jlong>(navigation.visibleCount), static_cast<jlong>(navigation.flags),
        navigation.localFrame, navigation.previousFrame, navigation.nextFrame, navigation.segmentStart, navigation.segmentEnd};
    env->SetLongArrayRegion(out, 0, 7, values);
    return JNI_TRUE;
}

AUREA_JNI jlong AUREA_FN(nativeQueryTimelineNavigation)(JNIEnv*, jclass, jlong handle, jlong layer,
        jlong frame, jint direction) {
    NativeContext* c = ctx_of(handle);
    i64 target = 0;
    return c && c->engine.query_timeline_navigation(static_cast<u64>(layer), static_cast<i64>(frame),
                                                    static_cast<i32>(direction), target)
        ? static_cast<jlong>(target) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeSeekTimelineEvent)(JNIEnv*, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.seek_timeline_event(static_cast<i64>(frame)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeOpenPrecomp)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.open_precomp(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

// 0.5.3: o grupo aberto NA timeline (EngineGroupInline.cpp) — sem entrar nele.
AUREA_JNI jboolean AUREA_FN(nativeSetInlineEditTarget)(JNIEnv*, jclass, jlong handle, jlong group, jlong layer) {
    NativeContext* context = ctx_of(handle);
    return context && context->engine.set_inline_edit_target(static_cast<u64>(group), static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryGroupLayers)(JNIEnv* env, jclass, jlong handle, jlong group, jobject rows,
                                                jint capacity, jobject blob, jint blobCapacity) {
    NativeContext* c = ctx_of(handle);
    auto* out = static_cast<bridge::LayerRow*>(buffer_ptr(env, rows));
    if (!c || !out) return 0;
    const u32 cap = row_capacity<bridge::LayerRow>(env, rows, capacity);
    const u32 blobCap = static_cast<u32>(std::min<jlong>(std::max(0, blobCapacity), buffer_capacity(env, blob)));
    return static_cast<jint>(c->engine.query_group_layers(static_cast<u64>(group), out, cap,
        static_cast<char*>(buffer_ptr(env, blob)), blobCap));
}

AUREA_JNI jint AUREA_FN(nativeSetGroupLayerRanges)(JNIEnv* env, jclass, jlong handle, jlong group,
                                                   jlongArray ids, jlongArray starts, jlongArray ends) {
    NativeContext* c = ctx_of(handle);
    if (!c || !ids || !starts || !ends) return -static_cast<jint>(Errc::InvalidArgument);
    const jsize n = env->GetArrayLength(ids);
    if (n <= 0 || n > 512 || env->GetArrayLength(starts) != n || env->GetArrayLength(ends) != n)
        return -static_cast<jint>(Errc::InvalidArgument);
    jlong idv[512], sv[512], ev[512];   // 12 KB de pilha; um arrasto dentro do grupo nunca chega perto
    env->GetLongArrayRegion(ids, 0, n, idv);
    env->GetLongArrayRegion(starts, 0, n, sv);
    env->GetLongArrayRegion(ends, 0, n, ev);
    static_assert(sizeof(jlong) == sizeof(u64) && sizeof(jlong) == sizeof(i64), "jlong de 64 bits");
    const Status s = c->engine.set_group_layer_ranges(static_cast<u64>(group), reinterpret_cast<const u64*>(idv),
        reinterpret_cast<const i64*>(sv), reinterpret_cast<const i64*>(ev), static_cast<u32>(n));
    return s.ok() ? 0 : -static_cast<jint>(s.code());
}

AUREA_JNI jboolean AUREA_FN(nativeEditGroupClipTime)(JNIEnv*, jclass, jlong handle, jlong group, jlong layer,
                                                     jint operation, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.edit_group_clip_time(static_cast<u64>(group), static_cast<u64>(layer),
        static_cast<u32>(operation), frame) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryGroupThumbnail)(JNIEnv* env, jclass, jlong handle, jlong group, jlong layer,
                                                   jint frame, jint height, jobject out, jintArray outWidth) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || height <= 0) return 0;
    u32 width = 0;
    const u32 bytes = c->engine.query_group_thumbnail(static_cast<u64>(group), static_cast<u64>(layer), frame,
        static_cast<u32>(height), dst, static_cast<u32>(buffer_capacity(env, out)), &width);
    if (bytes && outWidth && env->GetArrayLength(outWidth) > 0) {
        const jint w = static_cast<jint>(width);
        env->SetIntArrayRegion(outWidth, 0, 1, &w);
    }
    return static_cast<jint>(bytes);
}

AUREA_JNI jint AUREA_FN(nativeQueryGroupWaveform)(JNIEnv* env, jclass, jlong handle, jlong group, jlong layer,
                                                  jdouble startFrame, jdouble framesPerBucket, jint count, jobject out) {
    NativeContext* c = ctx_of(handle);
    if (!c || count <= 0) return 0;
    auto* dst = pod_buffer<u8>(env, out, count);
    if (!dst) return 0;
    return static_cast<jint>(c->engine.query_group_waveform(static_cast<u64>(group), static_cast<u64>(layer),
        startFrame, framesPerBucket, static_cast<u32>(count), dst));
}

AUREA_JNI jboolean AUREA_FN(nativeClosePrecomp)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.close_precomp() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativePrecompDepth)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.precomp_depth()) : 0;
}

AUREA_JNI jint AUREA_FN(nativeUndoSteps)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.undo_steps()) : 0;
}

AUREA_JNI jstring AUREA_FN(nativeCompositionName)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    const std::string n = c ? c->engine.current_composition_name() : std::string{};
    return utf_string(env, n.c_str());
}

AUREA_JNI jboolean AUREA_FN(nativeSetTimeRemap)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_time_remap(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeApplySpeedRamp)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.apply_speed_ramp(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeTrackPoint)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloat x, jfloat y,
                                           jboolean stabilize, jintArray trackedOut) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    u32 tracked = 0;
    const Result<u64> r = c->engine.track_point(static_cast<u64>(layer), x, y, stabilize == JNI_TRUE, &tracked);
    if (trackedOut && env->GetArrayLength(trackedOut) > 0) {
        const jint t = static_cast<jint>(tracked);
        env->SetIntArrayRegion(trackedOut, 0, 1, &t);
    }
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

// --- Máscaras (roto) e track matte ----------------------------------------------
namespace {
/// Pontos do caminho (6 floats cada) de um FloatArray; nulo = sem pontos.
std::vector<f32> mask_points(JNIEnv* env, jfloatArray pts, jint count, u32& n) {
    std::vector<f32> v;
    n = 0;
    if (!pts || count <= 0) return v;
    const jsize len = env->GetArrayLength(pts);
    n = static_cast<u32>(std::min<jint>(count, len / 6));
    v.resize(static_cast<usize>(n) * 6);
    if (n) env->GetFloatArrayRegion(pts, 0, static_cast<jsize>(v.size()), v.data());
    return v;
}
} // namespace

AUREA_JNI jint AUREA_FN(nativeAddMask)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray pts, jint count, jboolean closed) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -1;
    u32 n = 0;
    const std::vector<f32> v = mask_points(env, pts, count, n);
    return c->engine.add_mask(static_cast<u64>(layer), v.data(), n, closed == JNI_TRUE);
}

AUREA_JNI jint AUREA_FN(nativeAddMaskPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset, jfloat width, jfloat height) {
    NativeContext* c = ctx_of(handle);
    if (!c || preset < 0) return -1;
    return c->engine.add_mask_preset(static_cast<u64>(layer), static_cast<u32>(preset), width, height);
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveMask)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0 && c->engine.remove_mask(static_cast<u64>(layer), static_cast<u32>(mask)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskPath)(JNIEnv* env, jclass, jlong handle, jlong layer, jint mask, jfloatArray pts, jint count,
                                               jboolean closed, jboolean undo) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0) return JNI_FALSE;
    u32 n = 0;
    const std::vector<f32> v = mask_points(env, pts, count, n);
    return c->engine.set_mask_path(static_cast<u64>(layer), static_cast<u32>(mask), v.data(), n, closed == JNI_TRUE, undo == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskProps)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint op, jboolean inverted,
                                                jfloat feather, jfloat expansion, jfloat opacity) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0 && op >= 0
               && c->engine.set_mask_props(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(op), inverted == JNI_TRUE,
                                           feather, expansion, opacity) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0 && param >= 0 && c->engine.set_mask_param(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(param), value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleMaskParamKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint param) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0 && param >= 0 && c->engine.toggle_mask_param_key(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(param)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeToggleMaskPathKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask) {
    NativeContext* c = ctx_of(handle);
    bool keyed = false;
    // O losango do painel alterna, como no iOS: sem keyframe aqui marca, com keyframe
    // aqui tira. Só regravar deixava o keyframe impossível de apagar pelo painel.
    if (!c || mask < 0 || !c->engine.toggle_mask_path_key(static_cast<u64>(layer), static_cast<u32>(mask), &keyed)) return -1;
    return keyed ? 1 : 0;
}

AUREA_JNI jint AUREA_FN(nativeToggleMaskPointCurve)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint point) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0 || point < 0) return -1;
    return c->engine.toggle_mask_point_curve(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(point));
}

/// Floats necessários (escreve só se couberem em `out`).
AUREA_JNI jint AUREA_FN(nativeQueryMasks)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_masks(static_cast<u64>(layer), cap ? v.data() : nullptr, static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

// --- Rig 2D (Engine::query_rig e família) ------------------------------------
AUREA_JNI jint AUREA_FN(nativeQueryRig)(JNIEnv* env, jclass, jlong handle, jlong layer, jboolean bind, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_rig(static_cast<u64>(layer), bind == JNI_TRUE, cap ? v.data() : nullptr, static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

AUREA_JNI jint AUREA_FN(nativeRigAddJoint)(JNIEnv*, jclass, jlong handle, jlong layer, jint parent, jfloat x, jfloat y) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.rig_add_joint(static_cast<u64>(layer), parent, x, y) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRigMoveJoint)(JNIEnv*, jclass, jlong handle, jlong layer, jint joint, jfloat x, jfloat y,
                                                jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && joint >= 0 && c->engine.rig_move_joint(static_cast<u64>(layer), static_cast<u32>(joint), x, y, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeRigRemoveJoint)(JNIEnv*, jclass, jlong handle, jlong layer, jint joint) {
    NativeContext* c = ctx_of(handle);
    return c && joint >= 0 && c->engine.rig_remove_joint(static_cast<u64>(layer), static_cast<u32>(joint)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeRigClear)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.rig_clear(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeRigAutoHumanoid)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.rig_auto_humanoid(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeRigPoseJoint)(JNIEnv*, jclass, jlong handle, jlong layer, jint joint, jfloat x, jfloat y,
                                                jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && joint >= 0 && c->engine.rig_pose_joint(static_cast<u64>(layer), static_cast<u32>(joint), x, y, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeSetRigSetupLayer)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (c) c->engine.set_rig_setup_layer(static_cast<u64>(layer));
}

// --- 20/12/2026: criador de Ossos (Engine::query_rig_bones e família) --------
AUREA_JNI jint AUREA_FN(nativeQueryRigBones)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_rig_bones(static_cast<u64>(layer), cap ? v.data() : nullptr, static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

AUREA_JNI jobjectArray AUREA_FN(nativeRigJointNames)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    const auto names = c ? c->engine.rig_joint_names(static_cast<u64>(layer)) : std::vector<std::string>{};
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(names.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(names.size()); ++i) {
        jstring s = utf_string(env, names[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeRigRenameJoint)(JNIEnv* env, jclass, jlong handle, jlong layer, jint joint, jstring name) {
    NativeContext* c = ctx_of(handle);
    return c && joint >= 0 && c->engine.rig_rename_joint(static_cast<u64>(layer), static_cast<u32>(joint), to_string(env, name))
        ? JNI_TRUE : JNI_FALSE;
}

/// Edições dos ossos numa porta só. op: 0 junta nova (joint = pai ou −1; a, b =
/// x, y da composição; devolve o id), 1 mover a junta com as de baixo (a, b),
/// 2 ângulo (a °), 3 deslocamento da raiz (a, b px), 4 ◆ no playhead,
/// 5 raio de influência (a px; 0 = automático). Devolve ≥ 0 ok, −1 recusado.
AUREA_JNI jint AUREA_FN(nativeRigBoneEdit)(JNIEnv*, jclass, jlong handle, jlong layer, jint op, jint joint, jfloat a, jfloat b,
                                           jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -1;
    const u64 l = static_cast<u64>(layer);
    const bool cont = continuing == JNI_TRUE;
    const u32 j = static_cast<u32>(joint < 0 ? 0 : joint);
    auto ok = [](bool v) { return v ? 0 : -1; };
    switch (op) {
        case 0: return c->engine.rig_add_joint(l, joint, a, b, cont);
        case 1: return joint >= 0 ? ok(c->engine.rig_move_joint_tree(l, j, a, b, cont)) : -1;
        case 2: return joint >= 0 ? ok(c->engine.rig_set_joint_angle(l, j, a, cont)) : -1;
        case 3: return joint >= 0 ? ok(c->engine.rig_set_root_move(l, j, a, b, cont)) : -1;
        case 4: return joint >= 0 ? ok(c->engine.rig_toggle_joint_key(l, j)) : -1;
        case 5: return ok(c->engine.rig_set_influence(l, a, cont));
        default: return -1;
    }
}

AUREA_JNI jlongArray AUREA_FN(nativeRigAttachedLayers)(JNIEnv* env, jclass, jlong handle, jlong layer, jint joint) {
    NativeContext* c = ctx_of(handle);
    const std::vector<u64> ids = c ? c->engine.rig_attached_layers(static_cast<u64>(layer), joint) : std::vector<u64>{};
    jlongArray out = env->NewLongArray(static_cast<jsize>(ids.size()));
    if (!out) return nullptr;
    std::vector<jlong> v(ids.begin(), ids.end());
    if (!v.empty()) env->SetLongArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}

// --- Malha de deformação (Engine::query_mesh_warp e família) ------------------
AUREA_JNI jint AUREA_FN(nativeQueryMeshWarp)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || effect < 0) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_mesh_warp(static_cast<u64>(layer), static_cast<u32>(effect), cap ? v.data() : nullptr,
                                               static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

AUREA_JNI jboolean AUREA_FN(nativeMeshWarpDrag)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect, jint vertex, jint grip,
                                                jfloat u, jfloat v, jboolean autoKey, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && vertex >= 0 && grip >= 0
        && c->engine.mesh_warp_drag(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(vertex),
                                    static_cast<u32>(grip), u, v, autoKey == JNI_TRUE, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMeshWarpReset)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && c->engine.mesh_warp_reset(static_cast<u64>(layer), static_cast<u32>(effect)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMeshWarpToggleKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && c->engine.mesh_warp_toggle_key(static_cast<u64>(layer), static_cast<u32>(effect)) ? JNI_TRUE : JNI_FALSE;
}

// --- Fantoche (Engine::query_puppet e família; u, v = fração da camada) -------
static jint puppet_query(JNIEnv* env, jfloatArray out, u32 (*fn)(NativeContext*, u64, u32, f32*, u32), NativeContext* c,
                         jlong layer, jint effect) {
    if (!c || effect < 0) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = fn(c, static_cast<u64>(layer), static_cast<u32>(effect), cap ? v.data() : nullptr, static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

AUREA_JNI jint AUREA_FN(nativeQueryPuppet)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray out) {
    return puppet_query(env, out, [](NativeContext* c, u64 l, u32 e, f32* o, u32 n) { return c->engine.query_puppet(l, e, o, n); },
                        ctx_of(handle), layer, effect);
}

AUREA_JNI jint AUREA_FN(nativeQueryPuppetMesh)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray out) {
    return puppet_query(env, out, [](NativeContext* c, u64 l, u32 e, f32* o, u32 n) { return c->engine.query_puppet_mesh(l, e, o, n); },
                        ctx_of(handle), layer, effect);
}

AUREA_JNI jint AUREA_FN(nativePuppetAutoRigImage)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray pose, jboolean parts) {
    auto* c = ctx_of(handle);
    constexpr jsize count = 2 + 33 * 4;
    if (!c || effect < 0 || !pose || env->GetArrayLength(pose) != count) return -1;
    jfloat data[count];
    env->GetFloatArrayRegion(pose, 0, count, data);
    if (env->ExceptionCheck()) return -1;
    if (parts) return c->engine.puppet_auto_rig_parts(static_cast<u64>(layer), static_cast<u32>(effect), data, count);
    return c->engine.puppet_auto_rig_image(static_cast<u64>(layer), static_cast<u32>(effect), data, count);
}

AUREA_JNI jfloatArray AUREA_FN(nativeDetectIllustratedPose)(JNIEnv* env, jclass, jobject rgba,
                                                            jint width, jint height, jint stride, jstring prefix) {
    if (!rgba || width <= 0 || height <= 0 || stride <= 0 ||
        env->GetDirectBufferCapacity(rgba) < static_cast<jlong>(stride) * height) return nullptr;
    const auto* pixels = static_cast<const u8*>(env->GetDirectBufferAddress(rgba));
    const std::string model = to_string(env, prefix);
    f32 pose[aurea::ai::kIllustratedPoseFloats];
    if (!aurea::ai::detect_illustrated_pose(pixels, width, height, stride, model.c_str(), pose)) return nullptr;
    const auto count = static_cast<jsize>(aurea::ai::kIllustratedPoseFloats);
    jfloatArray result = env->NewFloatArray(count);
    if (result) env->SetFloatArrayRegion(result, 0, count, pose);
    return result;
}
AUREA_JNI jint AUREA_FN(nativePuppetAddPin)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect, jfloat u, jfloat v) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 ? c->engine.puppet_add_pin(static_cast<u64>(layer), static_cast<u32>(effect), u, v) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativePuppetMovePin)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect, jint pin, jfloat u, jfloat v,
                                                 jboolean autoKey, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && pin >= 0
        && c->engine.puppet_move_pin(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(pin), u, v,
                                     autoKey == JNI_TRUE, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativePuppetRemovePin)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect, jint pin) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && pin >= 0
        && c->engine.puppet_remove_pin(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(pin)) ? JNI_TRUE : JNI_FALSE;
}

/// 0.4.5: gira os pinos de `mask` em volta do pino `pivot` (o dedo de (u0, v0) a (u1, v1)).
AUREA_JNI jboolean AUREA_FN(nativePuppetRotatePins)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect, jint pivot, jint mask,
                                                   jfloat u0, jfloat v0, jfloat u1, jfloat v1, jboolean autoKey,
                                                   jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && pivot >= 0
        && c->engine.puppet_rotate_pins(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(pivot),
                                        static_cast<u32>(mask), u0, v0, u1, v1, autoKey == JNI_TRUE, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

// --- 1.1.6: rig do Fantoche (tipos de pino, balanço, parâmetros) --------------
AUREA_JNI jint AUREA_FN(nativeQueryPuppetRig)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray out) {
    return puppet_query(env, out, [](NativeContext* c, u64 l, u32 e, f32* o, u32 n) { return c->engine.query_puppet_rig(l, e, o, n); },
                        ctx_of(handle), layer, effect);
}

AUREA_JNI jint AUREA_FN(nativePuppetRigEdit)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint op, jint a, jint b,
                                             jfloatArray values, jboolean autoKey, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || effect < 0 || op < 0) return -1;
    std::vector<f32> v;
    if (values) {
        v.resize(static_cast<usize>(env->GetArrayLength(values)));
        if (!v.empty()) env->GetFloatArrayRegion(values, 0, static_cast<jsize>(v.size()), v.data());
        if (env->ExceptionCheck()) return -1;
    }
    return c->engine.puppet_rig_edit(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(op), a, b,
                                     v.empty() ? nullptr : v.data(), static_cast<u32>(v.size()), autoKey == JNI_TRUE,
                                     continuing == JNI_TRUE);
}

AUREA_JNI jobjectArray AUREA_FN(nativePuppetRigNames)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    const auto names = c && effect >= 0 ? c->engine.puppet_rig_names(static_cast<u64>(layer), static_cast<u32>(effect))
                                        : std::vector<std::string>{};
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(names.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(names.size()); ++i) {
        jstring s = utf_string(env, names[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativePuppetRigRename)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint param, jstring name) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && param >= 0
        && c->engine.puppet_rig_rename(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(param), to_string(env, name))
        ? JNI_TRUE : JNI_FALSE;
}

// --- 1.2.0 (F9): Deformadores (Engine::query_deformers / deformer_edit; layout no Engine.hpp) ---
AUREA_JNI jint AUREA_FN(nativeQueryDeformers)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray out) {
    return puppet_query(env, out, [](NativeContext* c, u64 l, u32 e, f32* o, u32 n) { return c->engine.query_deformers(l, e, o, n); },
                        ctx_of(handle), layer, effect);
}

AUREA_JNI jint AUREA_FN(nativeDeformerEdit)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint op, jint a, jint b,
                                            jfloatArray values, jboolean autoKey, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || effect < 0 || op < 0) return -1;
    std::vector<f32> v;
    if (values) {
        v.resize(static_cast<usize>(env->GetArrayLength(values)));
        if (!v.empty()) env->GetFloatArrayRegion(values, 0, static_cast<jsize>(v.size()), v.data());
        if (env->ExceptionCheck()) return -1;
    }
    return c->engine.deformer_edit(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(op), a, b,
                                   v.empty() ? nullptr : v.data(), static_cast<u32>(v.size()), autoKey == JNI_TRUE,
                                   continuing == JNI_TRUE);
}

AUREA_JNI jobjectArray AUREA_FN(nativeDeformerNames)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint kind) {
    NativeContext* c = ctx_of(handle);
    const auto names = c && effect >= 0 && kind >= 0
        ? c->engine.deformer_names(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(kind))
        : std::vector<std::string>{};
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(names.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(names.size()); ++i) {
        jstring s = utf_string(env, names[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeDeformerRename)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jint kind, jint index,
                                                  jstring name) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && kind >= 0 && index >= 0
        && c->engine.deformer_rename(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(kind),
                                     static_cast<u32>(index), to_string(env, name))
        ? JNI_TRUE : JNI_FALSE;
}

// --- Rig 2D de rosto (Engine::query_face_rig e família; u, v = fração da camada) ---
AUREA_JNI jint AUREA_FN(nativeQueryFaceRig)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jfloatArray out) {
    return puppet_query(env, out, [](NativeContext* c, u64 l, u32 e, f32* o, u32 n) { return c->engine.query_face_rig(l, e, o, n); },
                        ctx_of(handle), layer, effect);
}

AUREA_JNI jint AUREA_FN(nativeFaceRigAutoPlace)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 ? c->engine.face_rig_auto_place(static_cast<u64>(layer), static_cast<u32>(effect)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeFaceRigMoveHandle)(JNIEnv*, jclass, jlong handle, jlong layer, jint effect, jint h, jfloat u,
                                                     jfloat v, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && effect >= 0 && h >= 0
        && c->engine.face_rig_move_handle(static_cast<u64>(layer), static_cast<u32>(effect), static_cast<u32>(h), u, v,
                                          continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

/// Rig 2D v2 "Separar em partes" (pesado: chamar fora da UI). Devolve a camada
/// da pré-composição (e o Controle em out[0]) ou −Errc.
AUREA_JNI jlong AUREA_FN(nativeFaceRigSplitParts)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || effect < 0) return -static_cast<jlong>(Errc::InvalidArgument);
    u64 controller = 0;
    const auto r = c->engine.face_rig_split_parts(static_cast<u64>(layer), static_cast<u32>(effect), &controller);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    if (out && env->GetArrayLength(out) >= 1) {
        const jlong v = static_cast<jlong>(controller);
        env->SetLongArrayRegion(out, 0, 1, &v);
    }
    return static_cast<jlong>(*r);
}

// --- Aurea Live2D (Engine::query_character e família; a camada é a que a pessoa tocou) ---
AUREA_JNI jboolean AUREA_FN(nativeQueryCharacter)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(Engine::kCharacterFloats)) return JNI_FALSE;
    f32 v[Engine::kCharacterFloats];
    if (c->engine.query_character(static_cast<u64>(layer), v, Engine::kCharacterFloats) != Engine::kCharacterFloats) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(Engine::kCharacterFloats), v);
    return JNI_TRUE;
}

/// Pesado: fora da UI. A camada do personagem, ou −Errc.
AUREA_JNI jlong AUREA_FN(nativeCharacterCreate)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean alive) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidArgument);
    const auto r = c->engine.character_create(static_cast<u64>(layer), alive == JNI_TRUE);
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

// --- Corrigir partes (Engine::character_parts_*) ---
/// Pesado: fora da UI. 0 = aberto, ou −Errc.
AUREA_JNI jint AUREA_FN(nativeCharacterPartsOpen)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidArgument);
    const Status s = c->engine.character_parts_open(static_cast<u64>(layer));
    return s.ok() ? 0 : -static_cast<jint>(s.code());
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterPartsInfo)(JNIEnv* env, jclass, jlong handle, jintArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(Engine::kPartsInfo)) return JNI_FALSE;
    u32 v[Engine::kPartsInfo];
    if (!c->engine.character_parts_info(v)) return JNI_FALSE;
    jint o[Engine::kPartsInfo];
    for (u32 i = 0; i < Engine::kPartsInfo; ++i) o[i] = static_cast<jint>(v[i]);
    env->SetIntArrayRegion(out, 0, static_cast<jsize>(Engine::kPartsInfo), o);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterPartsStroke)(JNIEnv*, jclass, jlong handle, jfloat x0, jfloat y0, jfloat x1, jfloat y1, jfloat radius,
                                                        jint role, jboolean snap, jint phase) {
    NativeContext* c = ctx_of(handle);
    return c && role >= 0 && phase >= 0 && c->engine.character_parts_stroke(x0, y0, x1, y1, radius, static_cast<u32>(role), snap == JNI_TRUE, static_cast<u32>(phase))
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterPartsFill)(JNIEnv*, jclass, jlong handle, jfloat x, jfloat y, jint role) {
    NativeContext* c = ctx_of(handle);
    return c && role >= 0 && c->engine.character_parts_fill(x, y, static_cast<u32>(role)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterPartsUndo)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.character_parts_undo() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeCharacterPartsRoleAt)(JNIEnv*, jclass, jlong handle, jfloat x, jfloat y) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.character_parts_role_at(x, y)) : 255;
}

/// Pesado: fora da UI. Quantas partes mudaram, ou −Errc.
AUREA_JNI jint AUREA_FN(nativeCharacterPartsApply)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidArgument);
    const auto r = c->engine.character_parts_apply();
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}

AUREA_JNI void AUREA_FN(nativeCharacterPartsClose)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.character_parts_close();
}

/// O desenho com a parte `role` acesa em `rgba` (buffer direto, RGBA8 com alfa pré-multiplicado): serve ao Android e ao PC.
AUREA_JNI jboolean AUREA_FN(nativeCharacterPartsView)(JNIEnv* env, jclass, jlong handle, jint role, jobject rgba, jint width, jint height) {
    NativeContext* c = ctx_of(handle);
    if (!c || !rgba || role < 0 || width < 1 || height < 1 || width > 8192 || height > 8192) return JNI_FALSE;
    u8* const p = static_cast<u8*>(env->GetDirectBufferAddress(rgba));
    const usize n = static_cast<usize>(width) * static_cast<usize>(height);
    if (!p || env->GetDirectBufferCapacity(rgba) < static_cast<jlong>(n * 4)) return JNI_FALSE;
    if (!c->engine.character_parts_view(static_cast<u32>(role), static_cast<u32>(width), static_cast<u32>(height), p)) return JNI_FALSE;
    for (usize i = 0; i < n; ++i) {
        u8* const q = p + i * 4;
        const u32 a = q[3];
        if (a == 255) continue;
        for (u32 k = 0; k < 3; ++k) q[k] = static_cast<u8>((q[k] * a + 127) / 255);
    }
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterSet)(JNIEnv* env, jclass, jlong handle, jlong layer, jintArray params, jfloatArray values,
                                                jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || !params || !values) return JNI_FALSE;
    const jsize n = env->GetArrayLength(params);
    if (n < 1 || n > static_cast<jsize>(Engine::kCharacterParams) || env->GetArrayLength(values) != n) return JNI_FALSE;
    jint p[Engine::kCharacterParams];
    f32 v[Engine::kCharacterParams];
    u32 ids[Engine::kCharacterParams];
    env->GetIntArrayRegion(params, 0, n, p);
    env->GetFloatArrayRegion(values, 0, n, v);
    for (jsize i = 0; i < n; ++i) ids[i] = static_cast<u32>(p[i]);
    return c->engine.character_set(static_cast<u64>(layer), ids, v, static_cast<u32>(n), continuing == JNI_TRUE, false) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterPads)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(Engine::kPadFloats)) return JNI_FALSE;
    f32 v[Engine::kPadFloats];
    if (c->engine.query_character_pads(static_cast<u64>(layer), v, Engine::kPadFloats) != Engine::kPadFloats) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(Engine::kPadFloats), v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterPadMove)(JNIEnv*, jclass, jlong handle, jlong layer, jint pad, jfloat x, jfloat y, jint phase) {
    NativeContext* c = ctx_of(handle);
    return c && pad >= 0 && phase >= 0 && c->engine.character_pad_move(static_cast<u64>(layer), static_cast<u32>(pad), x, y, static_cast<u32>(phase))
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterExpression)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.character_expression(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterMotion)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jfloat seconds) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.character_motion(static_cast<u64>(layer), static_cast<u32>(index), seconds) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterBodyPose)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.character_body_pose(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

/// Pesado: fora da UI. Quadros com rosto, ou −Errc. `video` 0 = o arquivo `path`.
AUREA_JNI jint AUREA_FN(nativeCharacterCopyVideo)(JNIEnv* env, jclass, jlong handle, jlong layer, jlong video, jstring path, jfloatArray options) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidArgument);
    f32 o[8] = {};
    const jsize n = options ? std::min<jsize>(8, env->GetArrayLength(options)) : 0;
    if (n) env->GetFloatArrayRegion(options, 0, n, o);
    const auto r = c->engine.character_copy_video(static_cast<u64>(layer), static_cast<u64>(video), path ? to_string(env, path) : std::string{},
                                                  o, static_cast<u32>(n));
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterRetune)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray options, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || !options) return JNI_FALSE;
    f32 o[8] = {};
    const jsize n = std::min<jsize>(8, env->GetArrayLength(options));
    env->GetFloatArrayRegion(options, 0, n, o);
    return c->engine.character_retune(static_cast<u64>(layer), o, static_cast<u32>(n), continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeCharacterPoseKey)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.character_pose_key(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeCharacterClearKeys)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.character_clear_keys(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloat AUREA_FN(nativeCharacterProgress)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.character_progress() : 1.0f;
}

AUREA_JNI void AUREA_FN(nativeCharacterCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.character_cancel();
}

AUREA_JNI jfloat AUREA_FN(nativeFaceRigSplitProgress)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.face_rig_split_progress() : 1.0f;
}

/// Quadros rastreados, ou −Errc.
AUREA_JNI jint AUREA_FN(nativeTrackMask)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint mode) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0) return -static_cast<jint>(Errc::InvalidState);
    const Result<u32> r = c->engine.track_mask(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(std::max(0, mode)));
    if (!r.ok()) return -static_cast<jint>(r.status().code());
    return static_cast<jint>(*r);
}

AUREA_JNI jboolean AUREA_FN(nativeSetTrackMatte)(JNIEnv*, jclass, jlong handle, jlong layer, jlong matte, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && mode >= 0 && c->engine.set_track_matte(static_cast<u64>(layer), static_cast<u64>(matte), static_cast<u32>(mode))
               ? JNI_TRUE : JNI_FALSE;
}

/// {matte, modo} em `out` (matte 0 = nenhuma).
AUREA_JNI jboolean AUREA_FN(nativeQueryTrackMatte)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 2) return JNI_FALSE;
    u64 matte = 0;
    u32 mode = 0;
    if (!c->engine.query_track_matte(static_cast<u64>(layer), matte, mode)) return JNI_FALSE;
    const jlong v[2] = {static_cast<jlong>(matte), static_cast<jlong>(mode)};
    env->SetLongArrayRegion(out, 0, 2, v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetEcho)(JNIEnv*, jclass, jlong handle, jlong layer, jint count, jfloat delay, jfloat decay) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_echo(static_cast<u64>(layer), static_cast<u32>(std::max(0, count)), delay, decay) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetRgbTime)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat delay) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_rgb_time(static_cast<u64>(layer), delay) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryEcho)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 4) return JNI_FALSE;
    f32 v[4];
    if (!c->engine.query_echo(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 4, v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTransition)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean out, jint type, jint frames) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_transition(static_cast<u64>(layer), out == JNI_TRUE, static_cast<u32>(type),
                                         static_cast<u32>(std::max(0, frames))) ? JNI_TRUE : JNI_FALSE;
}

namespace {
/// Receita do texto 3D, campo a campo. O Kotlin manda e recebe os números num
/// FloatArray só: a ordem é o contrato entre os dois lados (kText3DFields).
// 0.5.4: 35..44 = estilo Cartoon (estilo, lateral auto, lateral RGB, brilho,
// contorno RGB, largura do contorno em px).
constexpr jint kText3DBaseFields = 45;
constexpr jint kText3DPathFields = 52;
// 2.0.0: 52..61 = estilo Brilho (meio RGB, pontas RGB, alcance, força, comprimento, direção).
constexpr jint kText3DFields = 62;

void write_text3d(const aurea::scene3d::Text3DSpec& s, f32* v) {
    v[0] = s.depth;
    v[1] = static_cast<f32>(s.alignment);
    v[2] = s.color.x; v[3] = s.color.y; v[4] = s.color.z;
    v[5] = s.bevel ? 1.0f : 0.0f;
    v[6] = s.bevelWidth;
    v[7] = s.bevelDepth;
    v[8] = static_cast<f32>(s.bevelSegments);
    v[9] = s.bevelRoundness;
    v[10] = s.metallic; v[11] = s.roughness; v[12] = s.specular; v[13] = s.occlusion;
    v[14] = s.emissive.x; v[15] = s.emissive.y; v[16] = s.emissive.z;
    v[17] = s.emissiveStrength;
    v[18] = s.regionMaterials ? 1.0f : 0.0f;
    v[19] = s.side.color.x; v[20] = s.side.color.y; v[21] = s.side.color.z;
    v[22] = s.side.metallic; v[23] = s.side.roughness;
    v[24] = s.bevelMat.color.x; v[25] = s.bevelMat.color.y; v[26] = s.bevelMat.color.z;
    v[27] = s.bevelMat.metallic; v[28] = s.bevelMat.roughness;
    v[29] = static_cast<f32>(s.animation); v[30] = s.animationDuration;
    v[31] = s.animationStagger; v[32] = s.animationAmount;
    v[33] = static_cast<f32>(s.surfaceFinish); v[34] = s.separateGlyphs ? 1.f : 0.f;
    v[35] = static_cast<f32>(s.style); v[36] = s.toonSideAuto ? 1.f : 0.f;
    v[37] = s.toonSideColor.x; v[38] = s.toonSideColor.y; v[39] = s.toonSideColor.z;
    v[40] = s.toonHighlight;
    v[41] = s.outlineColor.x; v[42] = s.outlineColor.y; v[43] = s.outlineColor.z;
    v[44] = s.outlineWidth;
    v[45] = s.helix ? 1.f : 0.f;
    v[46] = s.helixRadius;
    v[47] = s.helixTurns;
    v[48] = s.helixPitch;
    v[49] = s.helixPhase;
    v[50] = s.tubular ? 1.f : 0.f;
    v[51] = s.tubeRadius;
    v[52] = s.glowColor.x; v[53] = s.glowColor.y; v[54] = s.glowColor.z;
    v[55] = s.glowEdgeColor.x; v[56] = s.glowEdgeColor.y; v[57] = s.glowEdgeColor.z;
    v[58] = s.glowSize; v[59] = s.glowStrength;
    v[60] = s.dropLength; v[61] = s.dropAngle;
}

bool read_text3d(JNIEnv* env, jstring content, jfloatArray p, aurea::scene3d::Text3DSpec& s) {
    const char* text = utf_chars(env, content);
    s.content = text ? text : "";
    if (text) utf_release(env, content, text);
    if (!p) return false;
    const jint fields = env->GetArrayLength(p);
    if (fields < kText3DBaseFields) return false;
    f32 v[kText3DFields]{};
    env->GetFloatArrayRegion(p, 0, fields >= kText3DFields ? kText3DFields : fields >= kText3DPathFields ? kText3DPathFields : kText3DBaseFields, v);
    s.depth = v[0];
    s.alignment = static_cast<u32>(std::max(0.0f, v[1]));
    s.color = Vec4{v[2], v[3], v[4], 1.0f};
    s.bevel = v[5] >= 0.5f;
    s.bevelWidth = v[6];
    s.bevelDepth = v[7];
    s.bevelSegments = static_cast<u32>(std::clamp(v[8], 1.0f, 8.0f));
    s.bevelRoundness = v[9];
    s.metallic = v[10]; s.roughness = v[11]; s.specular = v[12]; s.occlusion = v[13];
    s.emissive = Vec3{v[14], v[15], v[16]};
    s.emissiveStrength = v[17];
    s.regionMaterials = v[18] >= 0.5f;
    s.side.color = Vec4{v[19], v[20], v[21], 1.0f};
    s.side.metallic = v[22]; s.side.roughness = v[23];
    s.bevelMat.color = Vec4{v[24], v[25], v[26], 1.0f};
    s.bevelMat.metallic = v[27]; s.bevelMat.roughness = v[28];
    s.animation = static_cast<u32>(std::clamp(v[29], 0.f, 4.f));
    s.animationDuration = std::clamp(v[30], .2f, 30.f);
    s.animationStagger = std::clamp(v[31], 0.f, 1.f);
    s.animationAmount = std::clamp(v[32], 0.f, 2.f);
    s.surfaceFinish = static_cast<u32>(std::clamp(v[33], 0.f, 4.f)); s.separateGlyphs = v[34] >= .5f;
    s.style = static_cast<u32>(std::clamp(v[35] + .5f, 0.f, 2.f));
    s.toonSideAuto = v[36] >= 0.5f;
    s.toonSideColor = Vec4{v[37], v[38], v[39], 1.0f};
    s.toonHighlight = v[40];
    s.outlineColor = Vec4{v[41], v[42], v[43], 1.0f};
    s.outlineWidth = v[44];
    if (fields >= kText3DFields) {
        s.glowColor = Vec4{v[52], v[53], v[54], 1.0f};
        s.glowEdgeColor = Vec4{v[55], v[56], v[57], 1.0f};
        s.glowSize = v[58]; s.glowStrength = v[59];
        s.dropLength = v[60]; s.dropAngle = v[61];
    }
    if (fields >= kText3DPathFields) {
        s.helix = v[45] >= .5f;
        s.helixRadius = v[46];
        s.helixTurns = v[47];
        s.helixPitch = v[48];
        s.helixPhase = v[49];
        s.tubular = v[50] >= .5f;
        s.tubeRadius = v[51];
    }
    aurea::scene3d::sanitize_text3d(s);
    return true;
}
} // namespace

AUREA_JNI jlong AUREA_FN(nativeAddText3d)(JNIEnv* env, jclass, jlong handle, jstring content, jfloatArray p, jstring fontPath) {
    NativeContext* c = ctx_of(handle);
    if (!c || !content) return -static_cast<jlong>(Errc::InvalidState);
    aurea::scene3d::Text3DSpec s;
    if (!read_text3d(env, content, p, s)) return -static_cast<jlong>(Errc::InvalidArgument);
    if (fontPath) { const char* v = utf_chars(env, fontPath); if (v) { s.fontPath = v; utf_release(env, fontPath, v); } }
    const Result<u64> res = c->engine.add_text3d(s);
    if (!res.ok()) return -static_cast<jlong>(res.status().code());
    return static_cast<jlong>(*res);
}

AUREA_JNI jboolean AUREA_FN(nativeSetText3d)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring content, jfloatArray p, jstring fontPath) {
    NativeContext* c = ctx_of(handle);
    if (!c || !content) return JNI_FALSE;
    aurea::scene3d::Text3DSpec s;
    // Preserve region emission and other recipe fields not exposed in the UI array.
    if (!c->engine.query_text3d(static_cast<u64>(layer), s)) return JNI_FALSE;
    if (!read_text3d(env, content, p, s)) return JNI_FALSE;
    if (fontPath) { const char* v = utf_chars(env, fontPath); if (v) { s.fontPath = v; utf_release(env, fontPath, v); } }
    return c->engine.set_text3d(static_cast<u64>(layer), s).ok() ? JNI_TRUE : JNI_FALSE;
}

/// Errc da última edição de texto 3D (0 = aplicada): o motivo de um setText3d falso.
/// Números lidos em Scene3DInputs.kt (text3dErrorMessage) e AureaModel.swift (text3DFailureKey).
static_assert(static_cast<int>(Errc::OutOfRange) == 2 && static_cast<int>(Errc::InvalidState) == 5
              && static_cast<int>(Errc::NotSupported) == 6 && static_cast<int>(Errc::OutOfMemory) == 8
              && static_cast<int>(Errc::BudgetExceeded) == 9 && static_cast<int>(Errc::Cancelled) == 25);
AUREA_JNI jint AUREA_FN(nativeLastText3dStatus)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.last_text3d_status()) : 0;
}

// PNG para 3D: a receita vai como o array de scene3d::image3d_to_fields.
AUREA_JNI jlong AUREA_FN(nativeAddImage3d)(JNIEnv* env, jclass, jlong handle, jstring path, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return -static_cast<jlong>(Errc::InvalidState);
    const auto text = [&](jstring value) {
        std::string out;
        if (const char* v = value ? utf_chars(env, value) : nullptr) { out = v; utf_release(env, value, v); }
        return out;
    };
    aurea::scene3d::Image3DSpec spec;
    spec.imagePath = text(path);
    const Result<u64> res = c->engine.add_image3d(spec, text(name));
    return res.ok() ? static_cast<jlong>(*res) : -static_cast<jlong>(res.status().code());
}

AUREA_JNI jboolean AUREA_FN(nativeQueryImage3d)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    aurea::scene3d::Image3DSpec spec;
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(aurea::scene3d::kImage3DFields)) return JNI_FALSE;
    if (!c->engine.query_image3d(static_cast<u64>(layer), spec)) return JNI_FALSE;
    f32 v[aurea::scene3d::kImage3DFields]{};
    aurea::scene3d::image3d_to_fields(spec, v);
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(aurea::scene3d::kImage3DFields), v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetImage3d)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray values) {
    NativeContext* c = ctx_of(handle);
    aurea::scene3d::Image3DSpec spec;
    if (!c || !values || env->GetArrayLength(values) < static_cast<jsize>(aurea::scene3d::kImage3DFields)) return JNI_FALSE;
    if (!c->engine.query_image3d(static_cast<u64>(layer), spec)) return JNI_FALSE;   // caminho e emissão não vêm no array
    f32 v[aurea::scene3d::kImage3DFields]{};
    env->GetFloatArrayRegion(values, 0, static_cast<jsize>(aurea::scene3d::kImage3DFields), v);
    aurea::scene3d::image3d_from_fields(v, spec);
    return c->engine.set_image3d(static_cast<u64>(layer), spec).ok() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeApplyImage3dPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    if (!c || preset < 0) return JNI_FALSE;
    return c->engine.apply_image3d_preset(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

// =============================================================================
// 1.1.5 Terreno 3D (scene3d/Terrain.hpp). A receita vai como o array de
// scene3d::terrain_to_fields (a mesma ordem no iOS); caminhos, escultura e
// máscara ficam no motor. As edições devolvem o Errc (0 = aplicada).
// =============================================================================
namespace {
std::string jni_text(JNIEnv* env, jstring value) {
    std::string out;
    if (const char* v = value ? utf_chars(env, value) : nullptr) { out = v; utf_release(env, value, v); }
    return out;
}
} // namespace

AUREA_JNI jlong AUREA_FN(nativeAddTerrain)(JNIEnv* env, jclass, jlong handle, jint preset, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c || preset < 0) return -static_cast<jlong>(Errc::InvalidState);
    const std::string label = jni_text(env, name);
    const Result<u64> res = c->engine.add_terrain(static_cast<u32>(preset), label.c_str());
    return res.ok() ? static_cast<jlong>(*res) : -static_cast<jlong>(res.status().code());
}

AUREA_JNI jboolean AUREA_FN(nativeQueryTerrain)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    aurea::scene3d::TerrainSpec spec;
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(aurea::scene3d::kTerrainFields)) return JNI_FALSE;
    if (!c->engine.query_terrain(static_cast<u64>(layer), spec)) return JNI_FALSE;
    f32 v[aurea::scene3d::kTerrainFields]{};
    aurea::scene3d::terrain_to_fields(spec, v);
    v[aurea::scene3d::terrain_field::MaxResolution] = static_cast<f32>(c->engine.terrain_max_resolution());
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(aurea::scene3d::kTerrainFields), v);
    return JNI_TRUE;
}

AUREA_JNI jint AUREA_FN(nativeSetTerrain)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray values, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    aurea::scene3d::TerrainSpec spec;
    if (!c || !values || env->GetArrayLength(values) < static_cast<jsize>(aurea::scene3d::kTerrainFields))
        return static_cast<jint>(Errc::InvalidArgument);
    if (!c->engine.query_terrain(static_cast<u64>(layer), spec)) return static_cast<jint>(Errc::InvalidArgument);
    f32 v[aurea::scene3d::kTerrainFields]{};
    env->GetFloatArrayRegion(values, 0, static_cast<jsize>(aurea::scene3d::kTerrainFields), v);
    aurea::scene3d::terrain_from_fields(v, spec);
    return static_cast<jint>(c->engine.set_terrain(static_cast<u64>(layer), spec, continuing == JNI_TRUE).code());
}

AUREA_JNI jint AUREA_FN(nativeApplyTerrainPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    if (!c || preset < 0) return static_cast<jint>(Errc::InvalidArgument);
    return static_cast<jint>(c->engine.apply_terrain_preset(static_cast<u64>(layer), static_cast<u32>(preset)).code());
}

AUREA_JNI jint AUREA_FN(nativeTerrainSculpt)(JNIEnv* env, jclass, jlong handle, jlong layer, jint op, jfloatArray points,
                                         jfloat radius, jfloat strength, jint phase) {
    NativeContext* c = ctx_of(handle);
    if (!c || op < 0 || phase < 0) return static_cast<jint>(Errc::InvalidArgument);
    std::vector<f32> uv;
    if (points) {
        const jsize n = env->GetArrayLength(points) / 2 * 2;
        uv.resize(static_cast<usize>(n));
        if (n) env->GetFloatArrayRegion(points, 0, n, uv.data());
    }
    return static_cast<jint>(c->engine.terrain_sculpt(static_cast<u64>(layer), static_cast<u32>(op), uv.empty() ? nullptr : uv.data(),
                                                      static_cast<u32>(uv.size() / 2), radius, strength, static_cast<u32>(phase)).code());
}

// 1.2.0 (F6): pincel de pintura de material (camada `slot`, suavidade 0 dura..1 suave).
AUREA_JNI jint AUREA_FN(nativeTerrainPaint)(JNIEnv* env, jclass, jlong handle, jlong layer, jint slot, jboolean erase,
                                        jfloatArray points, jfloat radius, jfloat strength, jfloat softness, jint phase) {
    NativeContext* c = ctx_of(handle);
    if (!c || slot < 0 || phase < 0) return static_cast<jint>(Errc::InvalidArgument);
    std::vector<f32> uv;
    if (points) {
        const jsize n = env->GetArrayLength(points) / 2 * 2;
        uv.resize(static_cast<usize>(n));
        if (n) env->GetFloatArrayRegion(points, 0, n, uv.data());
    }
    return static_cast<jint>(c->engine.terrain_paint(static_cast<u64>(layer), static_cast<u32>(slot), erase == JNI_TRUE,
                                                     uv.empty() ? nullptr : uv.data(), static_cast<u32>(uv.size() / 2),
                                                     radius, strength, softness, static_cast<u32>(phase)).code());
}

AUREA_JNI jint AUREA_FN(nativeSetTerrainHeightmap)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    const std::string p = jni_text(env, path);
    return static_cast<jint>(c->engine.set_terrain_heightmap(static_cast<u64>(layer), p.c_str()).code());
}

AUREA_JNI jint AUREA_FN(nativeExportTerrainHeightmap)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring path, jint format) {
    NativeContext* c = ctx_of(handle);
    if (!c || format < 0) return static_cast<jint>(Errc::InvalidState);
    const std::string p = jni_text(env, path);
    return static_cast<jint>(c->engine.export_terrain_heightmap(static_cast<u64>(layer), p.c_str(), static_cast<u32>(format)).code());
}

AUREA_JNI jint AUREA_FN(nativeSetTerrainMaterialMap)(JNIEnv* env, jclass, jlong handle, jlong layer, jint slot, jint map, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || slot < 0 || map < 0) return static_cast<jint>(Errc::InvalidArgument);
    const std::string p = jni_text(env, path);
    return static_cast<jint>(c->engine.set_terrain_material_map(static_cast<u64>(layer), static_cast<u32>(slot), static_cast<u32>(map), p.c_str()).code());
}

AUREA_JNI jint AUREA_FN(nativeResetTerrain)(JNIEnv*, jclass, jlong handle, jlong layer, jint what) {
    NativeContext* c = ctx_of(handle);
    if (!c || what < 0) return static_cast<jint>(Errc::InvalidArgument);
    return static_cast<jint>(c->engine.reset_terrain(static_cast<u64>(layer), static_cast<u32>(what)).code());
}

AUREA_JNI jbyteArray AUREA_FN(nativeTerrainPreview)(JNIEnv* env, jclass, jlong handle, jlong layer, jint size) {
    NativeContext* c = ctx_of(handle);
    if (!c || size < 16) return nullptr;
    const std::vector<u8> px = c->engine.terrain_preview(static_cast<u64>(layer), static_cast<u32>(size));
    if (px.empty()) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(px.size()));
    if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(px.size()), reinterpret_cast<const jbyte*>(px.data()));
    return out;
}

/// 0.5.4 Cartoon: o contorno no cabeçote (Engine::kText3DOutlineFloats floats:
/// largura px, R, G, B sRGB, ◆ da largura, ◆ da cor — 0 não, 1 animada, 2 aqui).
AUREA_JNI jboolean AUREA_FN(nativeQueryText3dOutline)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(aurea::Engine::kText3DOutlineFloats)) return JNI_FALSE;
    f32 v[aurea::Engine::kText3DOutlineFloats]{};
    if (!c->engine.query_text3d_outline(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(aurea::Engine::kText3DOutlineFloats), v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetText3dOutline)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    if (!c || param < 0) return JNI_FALSE;
    return c->engine.set_text3d_outline(static_cast<u64>(layer), static_cast<u32>(param), value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleText3dOutlineKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint group) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0) return JNI_FALSE;
    return c->engine.toggle_text3d_outline_key(static_cast<u64>(layer), static_cast<u32>(group)) ? JNI_TRUE : JNI_FALSE;
}

/// Material do texto 3D com keyframe (Engine::kText3DMaterialKeyFloats floats:
/// ◆ de cada linha — cor, metal, rugosidade, rugosidade da lateral, cor e metal
/// do chanfro — e os valores no cabeçote; ver Engine::query_text3d_material_keys).
AUREA_JNI jboolean AUREA_FN(nativeQueryText3dMaterialKeys)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(aurea::Engine::kText3DMaterialKeyFloats)) return JNI_FALSE;
    f32 v[aurea::Engine::kText3DMaterialKeyFloats]{};
    if (!c->engine.query_text3d_material_keys(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(aurea::Engine::kText3DMaterialKeyFloats), v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleText3dMaterialKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint row) {
    NativeContext* c = ctx_of(handle);
    if (!c || row < 0) return JNI_FALSE;
    return c->engine.toggle_text3d_material_key(static_cast<u64>(layer), static_cast<u32>(row)) ? JNI_TRUE : JNI_FALSE;
}

/// Luz do objeto com keyframe (Engine::kObjectLightFloats floats: luz e reflexo,
/// giro °, exposição, altura °, e o ◆ de cada um — 0 não, 1 animado, 2 aqui).
AUREA_JNI jboolean AUREA_FN(nativeQueryObjectLight)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < static_cast<jsize>(aurea::Engine::kObjectLightFloats)) return JNI_FALSE;
    f32 v[aurea::Engine::kObjectLightFloats]{};
    if (!c->engine.query_object_light(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(aurea::Engine::kObjectLightFloats), v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetObjectLightParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    if (!c || param < 0) return JNI_FALSE;
    return c->engine.set_object_light_param(static_cast<u64>(layer), static_cast<u32>(param), value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleObjectLightKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint param) {
    NativeContext* c = ctx_of(handle);
    if (!c || param < 0) return JNI_FALSE;
    return c->engine.toggle_object_light_key(static_cast<u64>(layer), static_cast<u32>(param)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeApplyText3dPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    if (!c || preset < 0) return JNI_FALSE;
    return c->engine.apply_text3d_preset(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetText3dTexture)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return JNI_FALSE;
    const char* value = utf_chars(env, path);
    if (!value) return JNI_FALSE;
    const std::string file(value);
    utf_release(env, path, value);
    return c->engine.set_text3d_texture(static_cast<u64>(layer), file).ok() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jstring AUREA_FN(nativeQueryText3dTexture)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    aurea::scene3d::Text3DSpec spec;
    if (!c || !c->engine.query_text3d(static_cast<u64>(layer), spec)) return nullptr;
    return utf_string(env, spec.texturePath.c_str());
}

/// Receita do texto 3D: devolve o texto (nulo = não é texto 3D) e preenche o
/// FloatArray com os kText3DFields campos de `write_text3d`.
AUREA_JNI jstring AUREA_FN(nativeQueryText3d)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < kText3DBaseFields) return nullptr;
    aurea::scene3d::Text3DSpec s;
    if (!c->engine.query_text3d(static_cast<u64>(layer), s)) return nullptr;
    f32 v[kText3DFields]{};
    write_text3d(s, v);
    const jint fields = env->GetArrayLength(out);
    env->SetFloatArrayRegion(out, 0, fields >= kText3DFields ? kText3DFields : fields >= kText3DPathFields ? kText3DPathFields : kText3DBaseFields, v);
    return utf_string(env, s.content.c_str());
}

/// Sombras do objeto 3D: projeta / recebe.
AUREA_JNI jstring AUREA_FN(nativeQueryText3dFont)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    aurea::scene3d::Text3DSpec s;
    if (!c || !c->engine.query_text3d(static_cast<u64>(layer), s)) return nullptr;
    return utf_string(env, s.fontPath.c_str());
}

AUREA_JNI jboolean AUREA_FN(nativeSetModelUnlitColors)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean enabled) {
    auto* c = ctx_of(handle);
    return c && c->engine.set_model_unlit_colors(static_cast<u64>(layer), enabled == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeModelUnlitColors)(JNIEnv*, jclass, jlong handle, jlong layer) {
    auto* c = ctx_of(handle);
    return c && c->engine.model_unlit_colors(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetModelShadows)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean cast, jboolean receive) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_model_shadows(static_cast<u64>(layer), cast == JNI_TRUE, receive == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryModelShadows)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 2) return JNI_FALSE;
    f32 v[2]{};
    if (!c->engine.query_model_shadows(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 2, v);
    return JNI_TRUE;
}

// --- Mostrar interior e miniatura de material (EngineShape3D.cpp) -----------------
AUREA_JNI jboolean AUREA_FN(nativeSetModelInterior)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_model_interior(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryModelInterior)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.query_model_interior(static_cast<u64>(layer))) : -1;
}

// --- 0.3.6 Textura do material (EngineMedia.cpp) --------------------------------------
AUREA_JNI jboolean AUREA_FN(nativeSetMaterialTextureImage)(JNIEnv* env, jclass, jlong handle, jlong layer, jint material, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path || material < 0) return JNI_FALSE;
    const char* p = utf_chars(env, path);
    if (!p) return JNI_FALSE;
    const bool ok = c->engine.set_material_texture_image(static_cast<u64>(layer), static_cast<u32>(material), p).ok();
    utf_release(env, path, p);
    return ok ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaterialTextureLayer)(JNIEnv*, jclass, jlong handle, jlong layer, jint material, jlong source) {
    NativeContext* c = ctx_of(handle);
    return c && material >= 0 && c->engine.set_material_texture_layer(static_cast<u64>(layer), static_cast<u32>(material),
                                                                       static_cast<u64>(source)).ok() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeClearMaterialTexture)(JNIEnv*, jclass, jlong handle, jlong layer, jint material) {
    NativeContext* c = ctx_of(handle);
    return c && material >= 0 && c->engine.clear_material_texture(static_cast<u64>(layer), static_cast<u32>(material)).ok()
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jstring AUREA_FN(nativeQueryMaterialTexture)(JNIEnv* env, jclass, jlong handle, jlong layer, jint material, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 2 || material < 0) return nullptr;
    u64 ref = 0;
    std::string name;
    const u32 kind = c->engine.query_material_texture(static_cast<u64>(layer), static_cast<u32>(material), &ref, &name);
    const jlong v[2]{static_cast<jlong>(kind), static_cast<jlong>(ref)};
    env->SetLongArrayRegion(out, 0, 2, v);
    return utf_string(env, name.c_str());
}

AUREA_JNI jlongArray AUREA_FN(nativeMaterialTextureLayers)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const std::vector<u64> ids = c->engine.material_texture_layers(static_cast<u64>(layer));
    jlongArray out = env->NewLongArray(static_cast<jsize>(ids.size()));
    if (!out) return nullptr;
    std::vector<jlong> v(ids.begin(), ids.end());
    if (!v.empty()) env->SetLongArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}

namespace {
/// RGBA8 (alfa reto) → ARGB por int, o formato de Bitmap.createBitmap(int[]).
jintArray argb_array(JNIEnv* env, const std::vector<u8>& rgba) {
    const jsize n = static_cast<jsize>(rgba.size() / 4u);
    jintArray out = n > 0 ? env->NewIntArray(n) : nullptr;
    if (!out) return nullptr;
    std::vector<jint> px(static_cast<usize>(n));
    for (jsize i = 0; i < n; ++i) {
        const u8* p = &rgba[static_cast<usize>(i) * 4u];
        px[static_cast<usize>(i)] = static_cast<jint>((static_cast<u32>(p[3]) << 24) | (static_cast<u32>(p[0]) << 16)
                                                      | (static_cast<u32>(p[1]) << 8) | p[2]);
    }
    env->SetIntArrayRegion(out, 0, n, px.data());
    return out;
}
} // namespace

AUREA_JNI jintArray AUREA_FN(nativeMaterialPreview)(JNIEnv* env, jclass, jlong handle, jlong layer, jint material, jint size) {
    NativeContext* c = ctx_of(handle);
    std::vector<u8> rgba;
    if (!c || material < 0 || size <= 0
        || !c->engine.material_preview(static_cast<u64>(layer), static_cast<u32>(material), static_cast<u32>(size), rgba)) return nullptr;
    return argb_array(env, rgba);
}

AUREA_JNI jintArray AUREA_FN(nativeText3DPresetPreview)(JNIEnv* env, jclass, jlong handle, jint preset, jint size) {
    NativeContext* c = ctx_of(handle);
    std::vector<u8> rgba;
    if (!c || preset < 0 || size <= 0
        || !c->engine.text3d_preset_preview(static_cast<u32>(preset), static_cast<u32>(size), rgba)) return nullptr;
    return argb_array(env, rgba);
}

/// Cartão de uma opção do painel Ambiente 3D (0 pronto, 1 luz, 2 chão), ARGB.
AUREA_JNI jintArray AUREA_FN(nativeSceneCardPreview)(JNIEnv* env, jclass, jlong handle, jint kind, jint index, jint width, jint height) {
    NativeContext* c = ctx_of(handle);
    std::vector<u8> rgba;
    if (!c || kind < 0 || index < 0 || width <= 0 || height <= 0
        || !c->engine.scene_card_preview(static_cast<u32>(kind), static_cast<u32>(index), static_cast<u32>(width), static_cast<u32>(height), rgba)) return nullptr;
    return argb_array(env, rgba);
}

// --- Formas 3D (Engine::add_shape3d e família; scene3d/Shape3D.hpp) -----------
AUREA_JNI jlong AUREA_FN(nativeLayerToImage3d)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring path, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.layer_to_image3d(static_cast<u64>(layer), to_string(env, path), to_string(env, name));
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

AUREA_JNI jlong AUREA_FN(nativeLayerTo3dObject)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    std::string label;
    if (name) { const char* v = utf_chars(env, name); if (v) { label = v; utf_release(env, name, v); } }
    const Result<u64> r = c->engine.layer_to_3d_object(static_cast<u64>(layer), label.c_str());
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeAddShape3d)(JNIEnv* env, jclass, jlong handle, jint kind, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c || kind < 0) return -static_cast<jlong>(Errc::InvalidState);
    std::string label;
    if (name) { const char* v = utf_chars(env, name); if (v) { label = v; utf_release(env, name, v); } }
    const Result<u64> r = c->engine.add_shape3d(static_cast<u32>(kind), label.c_str());
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

/// Receita: out[0] forma, out[1] nº de partes, depois 5 por parte (RGBA sRGB,
/// 1 = tem imagem). Devolve o nº de partes (−1 = não é forma 3D).
AUREA_JNI jint AUREA_FN(nativeQueryShape3d)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    constexpr jsize kFloats = 2 + 5 * static_cast<jsize>(aurea::scene3d::kShape3DMaxParts);
    if (!c || !out || env->GetArrayLength(out) < kFloats) return -1;
    aurea::scene3d::Shape3DSpec s;
    if (!c->engine.query_shape3d(static_cast<u64>(layer), s)) return -1;
    f32 v[kFloats]{};
    v[0] = static_cast<f32>(static_cast<u32>(s.kind));
    v[1] = static_cast<f32>(s.parts.size());
    for (usize i = 0; i < s.parts.size() && i < aurea::scene3d::kShape3DMaxParts; ++i) {
        f32* o = v + 2 + i * 5;
        o[0] = s.parts[i].color.x; o[1] = s.parts[i].color.y; o[2] = s.parts[i].color.z; o[3] = s.parts[i].color.w;
        o[4] = s.parts[i].image.empty() ? 0.0f : 1.0f;
    }
    env->SetFloatArrayRegion(out, 0, kFloats, v);
    return static_cast<jint>(s.parts.size());
}

/// Cor (nula = mantém) e imagem (nula = mantém, "" = tira) da parte (−1 = todas).
AUREA_JNI jboolean AUREA_FN(nativeSetShape3dPartStyle)(JNIEnv* env, jclass, jlong handle, jlong layer, jint part, jfloatArray rgba,
                                                       jstring image) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    f32 color[4]{};
    const bool hasColor = rgba && env->GetArrayLength(rgba) >= 4;
    if (hasColor) env->GetFloatArrayRegion(rgba, 0, 4, color);
    std::string path;
    if (image) { const char* v = utf_chars(env, image); if (v) { path = v; utf_release(env, image, v); } }
    return c->engine.set_shape3d_part_style(static_cast<u64>(layer), part, hasColor ? color : nullptr, image ? path.c_str() : nullptr).ok()
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryShapePbr)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    auto* c = ctx_of(handle);
    aurea::scene3d::Shape3DSpec spec;
    constexpr auto count = aurea::scene3d::ShapePbrSpec::optionCount;
    if (!c || !out || env->GetArrayLength(out) != count ||
        !c->engine.query_shape3d(static_cast<u64>(layer), spec)) return -1;
    const auto options = spec.pbr.options();
    env->SetFloatArrayRegion(out, 0, count, options.data());
    jint mask = 0;
    for (usize i = 0; i < spec.pbr.maps.size(); ++i) if (!spec.pbr.maps[i].empty()) mask |= 1 << i;
    return mask;
}

AUREA_JNI jint AUREA_FN(nativeSetShapePbr)(JNIEnv* env, jclass, jlong handle, jlong layer,
                                        jobjectArray paths, jfloatArray out) {
    auto* c = ctx_of(handle);
    constexpr auto count = aurea::scene3d::ShapePbrSpec::optionCount;
    constexpr auto mapCount = aurea::scene3d::kShapePbrMapCount;
    constexpr jint invalid = static_cast<jint>(aurea::Errc::InvalidArgument);
    if (!c || !paths || !out || env->GetArrayLength(paths) != mapCount || env->GetArrayLength(out) != count) return invalid;
    std::array<std::string, mapCount> storage;
    std::array<const char*, mapCount> maps{};
    for (jsize i = 0; i < mapCount; ++i) {
        const auto path = static_cast<jstring>(env->GetObjectArrayElement(paths, i));
        if (!path) {
            if (env->ExceptionCheck()) return invalid;
            continue;
        }
        const char* raw = utf_chars(env, path);
        if (raw) {
            storage[i] = raw;
            maps[i] = storage[i].c_str();
            utf_release(env, path, raw);
        }
        env->DeleteLocalRef(path);
        if (!raw) return invalid;
    }
    std::array<f32, count> options{};
    env->GetFloatArrayRegion(out, 0, count, options.data());
    if (env->ExceptionCheck()) return invalid;
    return static_cast<jint>(c->engine.set_shape3d_pbr(static_cast<u64>(layer), maps.data(), mapCount, options.data(), count).code());
}

AUREA_JNI jint AUREA_FN(nativeQueryShape3dParts)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_shape3d_parts(static_cast<u64>(layer), cap ? v.data() : nullptr, static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

AUREA_JNI jboolean AUREA_FN(nativeSetShape3dPart)(JNIEnv* env, jclass, jlong handle, jlong layer, jint part, jfloatArray values,
                                                  jint mask, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || part < 0 || !values || env->GetArrayLength(values) < 9) return JNI_FALSE;
    f32 v[9];
    env->GetFloatArrayRegion(values, 0, 9, v);
    return c->engine.set_shape3d_part(static_cast<u64>(layer), static_cast<u32>(part), v, static_cast<u32>(mask), continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeToggleShape3dPartKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint part) {
    NativeContext* c = ctx_of(handle);
    return c && part >= 0 ? c->engine.toggle_shape3d_part_key(static_cast<u64>(layer), static_cast<u32>(part)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeResetShape3dPart)(JNIEnv*, jclass, jlong handle, jlong layer, jint part) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.reset_shape3d_part(static_cast<u64>(layer), part) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryShape3dPartGizmo)(JNIEnv* env, jclass, jlong handle, jlong layer, jint part, jfloat length,
                                                         jfloatArray out, jboolean localSpace) {
    NativeContext* c = ctx_of(handle);
    if (!c || part < 0 || !out || env->GetArrayLength(out) < 8) return JNI_FALSE;
    f32 v[8];
    if (!c->engine.query_shape3d_part_gizmo(static_cast<u64>(layer), static_cast<u32>(part), length, v, localSpace == JNI_TRUE)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 8, v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeShape3dPartMove)(JNIEnv* env, jclass, jlong handle, jlong layer, jint part, jint axis, jfloat amount,
                                                   jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || part < 0 || axis < 0 || !out || env->GetArrayLength(out) < 3) return JNI_FALSE;
    f32 v[3];
    if (!c->engine.shape3d_part_move(static_cast<u64>(layer), static_cast<u32>(part), static_cast<u32>(axis), amount, v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 3, v);
    return JNI_TRUE;
}

/// Divide o cubo em [count] fatias no eixo [axis] (0 X, 1 Y, 2 Z). Devolve o
/// id do nulo do grupo (o mesmo da camada), ou −Errc.
AUREA_JNI jlong AUREA_FN(nativeSplitShape3d)(JNIEnv*, jclass, jlong handle, jlong layer, jint axis, jint count) {
    NativeContext* c = ctx_of(handle);
    if (!c || axis < 0 || count < 0) return -static_cast<jlong>(Errc::InvalidArgument);
    const Result<u64> r = c->engine.split_shape3d(static_cast<u64>(layer), static_cast<u32>(axis), static_cast<u32>(count));
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

// 0.4.1: Elementos › Aurora (camada de ajuste com o efeito Aurora; Engine::add_aurora).
AUREA_JNI jlong AUREA_FN(nativeAddAurora)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.add_aurora();
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

// 0.4.1: + › 3D › Reflective Floor (camada de ajuste com o efeito; Engine::add_reflective_floor).
AUREA_JNI jlong AUREA_FN(nativeAddReflectiveFloor)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.add_reflective_floor();
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeAddParticles)(JNIEnv*, jclass, jlong handle, jint preset) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.add_particles(static_cast<u32>(preset));
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jboolean AUREA_FN(nativeApplyParticlePreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.apply_particle_preset(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetParticleParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_particle_param(static_cast<u64>(layer), static_cast<u32>(param), value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryParticles)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    // Um slot por ParticleParam: o tamanho e o contrato, nao um numero solto.
    constexpr jsize kSlots = static_cast<jsize>(ParticleParam::Count);
    if (!c || !out || env->GetArrayLength(out) < kSlots) return JNI_FALSE;
    f32 v[kSlots];
    if (!c->engine.query_particles(static_cast<u64>(layer), v)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, kSlots, v);
    return JNI_TRUE;
}

// --- Aurea Particular 8.2: fonte, textura, malha e curvas ao longo da vida ---
AUREA_JNI jboolean AUREA_FN(nativeSetParticleSource)(JNIEnv*, jclass, jlong handle, jlong layer, jlong source) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_particle_source(static_cast<u64>(layer), static_cast<u64>(source)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetParticleTexture)(JNIEnv*, jclass, jlong handle, jlong layer, jlong image) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_particle_texture(static_cast<u64>(layer), static_cast<u64>(image)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetParticleMesh)(JNIEnv*, jclass, jlong handle, jlong layer, jlong model) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_particle_mesh(static_cast<u64>(layer), static_cast<u64>(model)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetParticleLifeCurve)(JNIEnv* env, jclass, jlong handle, jlong layer, jint kind,
                                                        jfloatArray values, jint count) {
    NativeContext* c = ctx_of(handle);
    if (!c || kind < 0 || kind > 2 || count < 0) return JNI_FALSE;
    const jsize per = kind == 0 ? 4 : 2;
    const jsize n = std::min<jsize>(count, static_cast<jsize>(ParticleData::kMaxLifeStops));
    f32 v[ParticleData::kMaxLifeStops * 4]{};
    if (n > 0) {
        if (!values || env->GetArrayLength(values) < n * per) return JNI_FALSE;
        env->GetFloatArrayRegion(values, 0, n * per, v);
    }
    return c->engine.set_particle_life_curves(static_cast<u64>(layer), static_cast<u32>(kind), v, static_cast<u32>(n))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryParticleLinks)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 4) return JNI_FALSE;
    u64 v[4]{};
    if (!c->engine.query_particle_links(static_cast<u64>(layer), v)) return JNI_FALSE;
    const jlong j[4] = {static_cast<jlong>(v[0]), static_cast<jlong>(v[1]), static_cast<jlong>(v[2]), static_cast<jlong>(v[3])};
    env->SetLongArrayRegion(out, 0, 4, j);
    return JNI_TRUE;
}

AUREA_JNI jint AUREA_FN(nativeQueryParticleCurve)(JNIEnv* env, jclass, jlong handle, jlong layer, jint kind, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || kind < 0 || kind > 2) return 0;
    f32 v[ParticleData::kMaxLifeStops * 4]{};
    const u32 cap = static_cast<u32>(std::min<jsize>(env->GetArrayLength(out), static_cast<jsize>(ParticleData::kMaxLifeStops * 4)));
    const u32 n = c->engine.query_particle_curve(static_cast<u64>(layer), static_cast<u32>(kind), v, cap);
    const jsize per = kind == 0 ? 4 : 2;
    if (n > 0) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n) * per, v);
    return static_cast<jint>(n);
}

AUREA_JNI jboolean AUREA_FN(nativeSetMotionBlur)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_motion_blur(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerAdjustment)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_adjustment(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerGuide)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_guide(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerLabel)(JNIEnv*, jclass, jlong handle, jlong layer, jint label) {
    NativeContext* c = ctx_of(handle);
    return c && label >= 0 && c->engine.set_layer_label(static_cast<u64>(layer), static_cast<u32>(label)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerClipToBelow)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_clip_to_below(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

// AE compositing: preservar transparência, tímida, "ocultar tímidas" e a queda do feather.
AUREA_JNI jboolean AUREA_FN(nativeSetLayerPreserveTransparency)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_preserve_transparency(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerShy)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_shy(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetHideShy)(JNIEnv*, jclass, jlong handle, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_hide_shy(on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeHideShy)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.hide_shy() ? JNI_TRUE : JNI_FALSE;
}

// AE layers (EngineAeLayers.cpp): qualidade, clipe do modelo 3D, guias da prévia.
AUREA_JNI jboolean AUREA_FN(nativeSetLayerQuality)(JNIEnv*, jclass, jlong handle, jlong layer, jint quality, jint sampling) {
    NativeContext* c = ctx_of(handle);
    return c && quality >= 0 && sampling >= 0
        && c->engine.set_layer_quality(static_cast<u64>(layer), static_cast<u32>(quality), static_cast<u32>(sampling)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetModelAnimationClip)(JNIEnv*, jclass, jlong handle, jlong layer, jint clip) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_model_animation_clip(static_cast<u64>(layer), static_cast<i32>(clip)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeModelAnimationClip)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.model_animation_clip(static_cast<u64>(layer))) : -1;
}

AUREA_JNI jobjectArray AUREA_FN(nativeModelAnimationClips)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    const auto names = c ? c->engine.model_animation_clips(static_cast<u64>(layer)) : std::vector<std::string>{};
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(names.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(names.size()); ++i) {
        jstring s = utf_string(env, names[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

// --- Painel do modelo 3D (EngineModelPanel.cpp): Animação e Material ------------
AUREA_JNI jboolean AUREA_FN(nativeSetModelAnimationParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && param >= 0 && c->engine.set_model_animation_param(static_cast<u64>(layer), static_cast<u32>(param), value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleModelAnimationKey)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.toggle_model_animation_key(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryModelAnimation)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    // v76: os 14 valores (Começar em, De trás para frente, Ida e volta, Velocidade com ◆).
    f32 values[Engine::kModelAnimationValuesV76]{};
    if (!c || !c->engine.query_model_animation(static_cast<u64>(layer), values, Engine::kModelAnimationValuesV76)) return nullptr;
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(Engine::kModelAnimationValuesV76));
    if (out) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(Engine::kModelAnimationValuesV76), values);
    return out;
}

/// v76: ◆ de um parâmetro da Animação (0 Evolução, 2 Velocidade).
AUREA_JNI jboolean AUREA_FN(nativeToggleModelAnimationParamKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint param) {
    NativeContext* c = ctx_of(handle);
    return c && param >= 0 && c->engine.toggle_model_animation_param_key(static_cast<u64>(layer), static_cast<u32>(param)) ? JNI_TRUE : JNI_FALSE;
}

/// v76: posição do modelo — 0 assentar no chão, 1 centralizar, 2 ajustar à tela.
AUREA_JNI jboolean AUREA_FN(nativePlaceModelLayer)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && mode >= 0 && c->engine.place_model_layer(static_cast<u64>(layer), static_cast<u32>(mode)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeResetLayerPosition)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.reset_layer_position(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

/// v76: emissão do material no cabeçote {R, G, B, força}; `material` −1 = o modelo inteiro.
AUREA_JNI jfloatArray AUREA_FN(nativeQueryMaterialEmission)(JNIEnv* env, jclass, jlong handle, jlong layer, jint material) {
    NativeContext* c = ctx_of(handle);
    f32 values[4]{};
    if (!c || !c->engine.query_material_emission(static_cast<u64>(layer), static_cast<u32>(material), values, 4)) return nullptr;
    jfloatArray out = env->NewFloatArray(4);
    if (out) env->SetFloatArrayRegion(out, 0, 4, values);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeApplyModelMaterialPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && preset >= 0 && c->engine.apply_model_material_preset(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeModelMaterialPreset)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.model_material_preset(static_cast<u64>(layer))) : -1;
}

/// Os mesmos visuais numa parte só (`material`; −1 = o objeto inteiro).
AUREA_JNI jboolean AUREA_FN(nativeApplyModelMaterialPresetTo)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset, jint material) {
    NativeContext* c = ctx_of(handle);
    return c && preset >= 0 && c->engine.apply_model_material_preset(static_cast<u64>(layer), static_cast<u32>(preset), static_cast<u32>(material))
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeModelMaterialPresetOf)(JNIEnv*, jclass, jlong handle, jlong layer, jint material) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.model_material_preset(static_cast<u64>(layer), static_cast<u32>(material))) : -1;
}

/// Material avançado no cabeçote: 20 valores, 20 estados de keyframe (0/1/2) e o desenho em uso.
AUREA_JNI jfloatArray AUREA_FN(nativeQueryMaterialLobes)(JNIEnv* env, jclass, jlong handle, jlong layer, jint material) {
    NativeContext* c = ctx_of(handle);
    constexpr u32 count = aurea::Engine::kMaterialLobeValues;
    f32 values[count]{};
    if (!c || !c->engine.query_material_lobes(static_cast<u64>(layer), static_cast<u32>(material), values, count)) return nullptr;
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(count));
    if (out) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(count), values);
    return out;
}

AUREA_JNI jintArray AUREA_FN(nativeModelMaterialPresetPreview)(JNIEnv* env, jclass, jlong handle, jlong layer, jint preset, jint size) {
    NativeContext* c = ctx_of(handle);
    std::vector<u8> rgba;
    if (!c || preset < 0 || size <= 0
        || !c->engine.model_material_preset_preview(static_cast<u64>(layer), static_cast<u32>(preset), static_cast<u32>(size), rgba)) return nullptr;
    return argb_array(env, rgba);
}

/// `material` −1 = o modelo inteiro (Engine::kAllMaterials).
AUREA_JNI jboolean AUREA_FN(nativeToggleMaterialKeys)(JNIEnv*, jclass, jlong handle, jlong layer, jint material, jint paramMask) {
    NativeContext* c = ctx_of(handle);
    return c && paramMask > 0 && c->engine.toggle_material_keys(static_cast<u64>(layer), static_cast<u32>(material), static_cast<u32>(paramMask))
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeSetPreviewGuides)(JNIEnv*, jclass, jlong handle, jint flags, jfloat gridSpacing, jint rgb, jint blend) {
    NativeContext* c = ctx_of(handle);
    if (c && flags >= 0) c->engine.set_preview_guides(static_cast<u32>(flags), gridSpacing,
                                                    static_cast<u32>(rgb), static_cast<u32>(blend));
}

AUREA_JNI jint AUREA_FN(nativePreviewGuides)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.preview_guides()) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskFalloff)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint falloff) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0 && falloff >= 0
               && c->engine.set_mask_falloff(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(falloff)) ? JNI_TRUE : JNI_FALSE;
}

// Lote M (EngineAeMasks.cpp): máscaras e rig do AE. Só o Aurea PC tem tela para isto.
AUREA_JNI jboolean AUREA_FN(nativePinLayerMasks)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean pinned) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.pin_layer_masks(static_cast<u64>(layer), pinned == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskFlags)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint flags, jint change) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0 && flags >= 0 && change >= 0
               && c->engine.set_mask_flags(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<u32>(flags), static_cast<u32>(change))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskRotoTension)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jint point,
                                                      jfloat tension, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0
               && c->engine.set_mask_roto_tension(static_cast<u64>(layer), static_cast<u32>(mask),
                                                  point < 0 ? kInvalidIndex : static_cast<u32>(point), tension, continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMaskFeatherXY)(JNIEnv*, jclass, jlong handle, jlong layer, jint mask, jfloat x, jfloat y,
                                                    jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && mask >= 0
               && c->engine.set_mask_feather_xy(static_cast<u64>(layer), static_cast<u32>(mask), x, y, continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

/// `points` = 5 floats por ponto (trecho, t, raio, tensão, segurar); nulo/vazio tira todos.
AUREA_JNI jboolean AUREA_FN(nativeSetMaskFeatherPoints)(JNIEnv* env, jclass, jlong handle, jlong layer, jint mask,
                                                        jfloatArray points, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0) return JNI_FALSE;
    const jsize n = points ? env->GetArrayLength(points) : 0;
    if (n % static_cast<jsize>(Engine::kFeatherPointFloats) != 0) return JNI_FALSE;
    std::vector<f32> v(static_cast<usize>(n));
    if (n > 0) env->GetFloatArrayRegion(points, 0, n, v.data());
    return c->engine.set_mask_feather_points(static_cast<u64>(layer), static_cast<u32>(mask), v.empty() ? nullptr : v.data(),
                                             static_cast<u32>(n) / Engine::kFeatherPointFloats, continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

/// Floats necessários (escreve só se couberem em `out`).
AUREA_JNI jint AUREA_FN(nativeQueryMaskExtras)(JNIEnv* env, jclass, jlong handle, jlong layer, jint mask, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_mask_extras(static_cast<u64>(layer), static_cast<u32>(mask), cap ? v.data() : nullptr,
                                                 static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

/// Free Transform Points: `indices` nulo/vazio = todos os pontos; `m6` = a b c d tx ty.
AUREA_JNI jboolean AUREA_FN(nativeTransformMaskPoints)(JNIEnv* env, jclass, jlong handle, jlong layer, jint mask,
                                                       jintArray indices, jfloatArray m6, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0 || !m6 || env->GetArrayLength(m6) < 6) return JNI_FALSE;
    f32 m[6];
    env->GetFloatArrayRegion(m6, 0, 6, m);
    const jsize n = indices ? env->GetArrayLength(indices) : 0;
    std::vector<jint> raw(static_cast<usize>(n));
    if (n > 0) env->GetIntArrayRegion(indices, 0, n, raw.data());
    std::vector<u32> idx;
    idx.reserve(raw.size());
    for (const jint i : raw) { if (i < 0) return JNI_FALSE; idx.push_back(static_cast<u32>(i)); }
    return c->engine.transform_mask_points(static_cast<u64>(layer), static_cast<u32>(mask), idx.empty() ? nullptr : idx.data(),
                                           static_cast<u32>(idx.size()), m, continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

/// Create Nulls from Paths. Nulos criados, ou −Errc.
AUREA_JNI jint AUREA_FN(nativeCreateNullsFromPath)(JNIEnv*, jclass, jlong handle, jlong layer, jint pathKind, jint a, jint b,
                                                   jint mode, jboolean loop) {
    NativeContext* c = ctx_of(handle);
    if (!c || pathKind < 0 || a < 0 || b < 0 || mode < 0 || mode > 2) return -static_cast<jint>(Errc::InvalidState);
    const Result<u32> r = c->engine.create_nulls_from_path(static_cast<u64>(layer), static_cast<u32>(pathKind), static_cast<u32>(a),
                                                           static_cast<u32>(b), static_cast<Engine::NullsFromPath>(mode),
                                                           loop == JNI_TRUE);
    if (!r.ok()) return -static_cast<jint>(r.status().code());
    return static_cast<jint>(*r);
}

AUREA_JNI jboolean AUREA_FN(nativeClearPathDrivers)(JNIEnv*, jclass, jlong handle, jlong layer, jint pathKind, jint a, jint b) {
    NativeContext* c = ctx_of(handle);
    return c && pathKind >= 0 && a >= 0 && b >= 0
               && c->engine.clear_path_drivers(static_cast<u64>(layer), static_cast<u32>(pathKind), static_cast<u32>(a), static_cast<u32>(b))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeClearPathFollow)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.clear_path_follow(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryPathRig)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> v(static_cast<usize>(cap));
    const u32 need = c->engine.query_path_rig(static_cast<u64>(layer), cap ? v.data() : nullptr, static_cast<u32>(cap));
    if (need && need <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(need), v.data());
    return static_cast<jint>(need);
}

/// Auto-trace (síncrono: fora da thread de UI). Máscaras criadas, ou −Errc.
/// `outLayer` (opcional, 1 long) recebe a camada que ganhou as máscaras.
AUREA_JNI jint AUREA_FN(nativeAutoTrace)(JNIEnv* env, jclass, jlong handle, jlong layer, jint channel, jfloat threshold,
                                         jfloat tolerance, jfloat minArea, jfloat cornerRoundness, jboolean workArea,
                                         jboolean newLayer, jboolean invert, jlongArray outLayer) {
    NativeContext* c = ctx_of(handle);
    if (!c || channel < 0) return -static_cast<jint>(Errc::InvalidState);
    Engine::AutoTraceOptions o;
    o.channel = static_cast<u32>(channel);
    o.threshold = threshold;
    o.tolerance = tolerance;
    o.minArea = minArea;
    o.cornerRoundness = cornerRoundness;
    o.workArea = workArea == JNI_TRUE;
    o.newLayer = newLayer == JNI_TRUE;
    o.invert = invert == JNI_TRUE;
    u64 target = 0;
    const Result<u32> r = c->engine.auto_trace(static_cast<u64>(layer), o, &target);
    if (!r.ok()) return -static_cast<jint>(r.status().code());
    if (outLayer && env->GetArrayLength(outLayer) >= 1) {
        const jlong id = static_cast<jlong>(target);
        env->SetLongArrayRegion(outLayer, 0, 1, &id);
    }
    return static_cast<jint>(*r);
}

// AE animation (EngineAeAnimation.cpp): texto-fonte, auto-orientar e câmera de dois nós.
AUREA_JNI jlong AUREA_FN(nativeAddTextSourceKey)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.add_text_source_key(static_cast<u64>(layer))) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextSourceKey)(JNIEnv* env, jclass, jlong handle, jlong layer, jlong frame, jstring content) {
    NativeContext* c = ctx_of(handle);
    if (!c || !content) return JNI_FALSE;
    return c->engine.set_text_source_key(static_cast<u64>(layer), frame, to_string(env, content)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeDeleteTextSourceKey)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.delete_text_source_key(static_cast<u64>(layer), frame) ? JNI_TRUE : JNI_FALSE;
}

/// Quadros LOCAIS dos keys do texto-fonte (nunca nulo).
AUREA_JNI jlongArray AUREA_FN(nativeTextSourceKeys)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::vector<i64> frames(256);
    const u32 n = c ? c->engine.query_text_source_keys(static_cast<u64>(layer), frames.data(), 256) : 0u;
    const jsize count = static_cast<jsize>(std::min<u32>(n, 256u));
    jlongArray out = env->NewLongArray(count);
    if (out && count > 0) env->SetLongArrayRegion(out, 0, count, reinterpret_cast<const jlong*>(frames.data()));
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerAutoOrient)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && mode >= 0 && c->engine.set_layer_auto_orient(static_cast<u64>(layer), static_cast<u32>(mode)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeLayerAutoOrient)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.query_layer_auto_orient(static_cast<u64>(layer)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeSetCameraTwoNode)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_camera_two_node(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetCameraPoi)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat x, jfloat y, jfloat z, jboolean undo) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_camera_poi(static_cast<u64>(layer), x, y, z, undo == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

/// {dois nós (0/1), x, y, z} no cabeçote; nulo = não é câmera.
AUREA_JNI jfloatArray AUREA_FN(nativeCameraPoi)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    f32 v[4]{};
    if (!c || !c->engine.query_camera_poi(static_cast<u64>(layer), v)) return nullptr;
    jfloatArray out = env->NewFloatArray(4);
    if (out) env->SetFloatArrayRegion(out, 0, 4, v);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerSolo)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_solo(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeMergeUndo)(JNIEnv*, jclass, jlong handle, jlong mark) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.merge_undo(mark)) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeSetSoundSolo)(JNIEnv* env, jclass, jlong handle, jlongArray layers) {
    NativeContext* c = ctx_of(handle);
    if (!c || !layers) return JNI_FALSE;
    const jsize n = env->GetArrayLength(layers);
    std::vector<u64> v(static_cast<usize>(n));
    env->GetLongArrayRegion(layers, 0, n, reinterpret_cast<jlong*>(v.data()));
    return c->engine.set_sound_solo(v.data(), static_cast<u32>(n)) ? JNI_TRUE : JNI_FALSE;
}

/// Camadas cujo nome/texto contém a consulta (frente → fundo). Nunca nulo.
AUREA_JNI jlongArray AUREA_FN(nativeSearchLayers)(JNIEnv* env, jclass, jlong handle, jstring query) {
    NativeContext* c = ctx_of(handle);
    std::vector<u64> ids;
    if (c && query) ids = c->engine.search_layers(to_string(env, query));
    jlongArray arr = env->NewLongArray(static_cast<jsize>(ids.size()));
    if (arr && !ids.empty()) {
        std::vector<jlong> v(ids.begin(), ids.end());
        env->SetLongArrayRegion(arr, 0, static_cast<jsize>(v.size()), v.data());
    }
    return arr;
}

/// Estado térmico do PowerManager (THERMAL_STATUS_*: 0 nenhum … 6 desligando).
/// A tradução mora no núcleo (`thermal_state_from_android`, testada no host):
/// 0 NONE → NORMAL · 1 LIGHT → WARM · 2 MODERATE, 3 SEVERE → HOT ·
/// 4 CRITICAL e acima → CRITICAL.
AUREA_JNI void AUREA_FN(nativeSetThermal)(JNIEnv*, jclass, jlong handle, jint status) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
    const ThermalState t = thermal_state_from_android(static_cast<i32>(status));
    c->engine.set_thermal(static_cast<u32>(t.level), t.throttling);
}

/// 0.5.3 (P0-7): degrau de memória do export (0..3, export/ExportMemory.hpp); vale na próxima partida.
AUREA_JNI void AUREA_FN(nativeSetExportMemoryStep)(JNIEnv*, jclass, jlong handle, jint step) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_export_memory_step(static_cast<u32>(std::max<jint>(0, step)));
}

/// Foto de base das prévias de efeito: RGBA8 (alfa reto), largura × altura.
AUREA_JNI jboolean AUREA_FN(nativeSetEffectPreviewSource)(JNIEnv* env, jclass, jlong handle, jbyteArray rgba, jint width, jint height) {
    NativeContext* c = ctx_of(handle);
    if (!c || !rgba || width <= 0 || height <= 0) return JNI_FALSE;
    const jsize n = env->GetArrayLength(rgba);
    if (n < width * height * 4) return JNI_FALSE;
    std::vector<u8> px(static_cast<usize>(n));
    env->GetByteArrayRegion(rgba, 0, n, reinterpret_cast<jbyte*>(px.data()));
    return c->engine.set_effect_preview_source(px.data(), static_cast<u32>(width), static_cast<u32>(height)) ? JNI_TRUE : JNI_FALSE;
}

/// O que o motor decidiu para ESTE aparelho, em números.
///
/// A UI mostra o que foi decidido — não um "otimizado!" sem lastro. O layout
/// dos slots é o de `write_device_report` (DeviceCapabilities.hpp), o mesmo
/// que o `DeviceReport.kt` lê; um array menor que ele é recusado.
AUREA_JNI jboolean AUREA_FN(nativeDeviceReport)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return JNI_FALSE;
    if (env->GetArrayLength(out) < static_cast<jsize>(kDeviceReportSlots)) return JNI_FALSE;
    i64 report[kDeviceReportSlots];
    write_device_report(c->engine.caps(), report);
    jlong copy[kDeviceReportSlots];
    for (u32 i = 0; i < kDeviceReportSlots; ++i) copy[i] = static_cast<jlong>(report[i]);
    env->SetLongArrayRegion(out, 0, static_cast<jsize>(kDeviceReportSlots), copy);
    return JNI_TRUE;
}

/// Nome da GPU, versão do driver e o resumo de uma linha — para a tela de
/// Ajustes mostrar o aparelho, não um rótulo genérico.
AUREA_JNI jstring AUREA_FN(nativeDeviceSummary)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "");
    const DeviceCapabilities& caps = c->engine.caps();
    std::string s = caps.gpu().deviceName;
    if (!caps.gpu().driverVersion.empty()) s += " · " + caps.gpu().driverVersion;
    if (s.empty()) s = "GPU não identificada";
    return utf_string(env, s.c_str());
}

// --- Proxy de edição ("Otimizar vídeos pesados", 0.2.5) ---------------------
// A política e a fila são do motor (PreviewProxyService); a UI escolhe o modo,
// lê o progresso e limpa o cache. Mesmo contrato do AureaEngine.mm.

/// UI v2 (teste): refino da prévia parada em 100 ms (v1: 250 ms). Par do AureaEngine.mm.
AUREA_JNI void AUREA_FN(nativeSetQuickRefine)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_quick_refine(on == JNI_TRUE);
}

/// UI v2: dividir leva a metade da direita ao topo da pilha. Par do AureaEngine.mm.
AUREA_JNI void AUREA_FN(nativeSetSplitToTop)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_split_to_top(on == JNI_TRUE);
}

/// UI v2: duração da camada nova em segundos (0 = regra de antes). Par do AureaEngine.mm.
AUREA_JNI void AUREA_FN(nativeSetNewLayerSeconds)(JNIEnv*, jclass, jlong handle, jfloat seconds) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_new_layer_seconds(static_cast<f32>(seconds));
}

/// 0 Automático · 1 Sempre · 2 Desligado.
AUREA_JNI void AUREA_FN(nativeSetProxyMode)(JNIEnv*, jclass, jlong handle, jint mode) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_proxy_mode(static_cast<u32>(std::max(0, mode)));
}

AUREA_JNI jint AUREA_FN(nativeProxyMode)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.proxy_mode()) : 0;
}

/// [0] na fila · [1] gerando · [2] prontos · [3] falharam · [4] progresso do
/// que está sendo gerado, em milésimos.
AUREA_JNI jboolean AUREA_FN(nativeProxySummary)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 5) return JNI_FALSE;
    const ProxySummary s = c->engine.proxy_summary();
    const jlong v[5] = {static_cast<jlong>(s.queued), static_cast<jlong>(s.generating), static_cast<jlong>(s.ready),
                        static_cast<jlong>(s.failed), static_cast<jlong>(s.progress * 1000.0f + 0.5f)};
    env->SetLongArrayRegion(out, 0, 5, v);
    return JNI_TRUE;
}

/// Proxy do vídeo da camada: estado (ProxyState) nos 8 bits baixos, progresso
/// em milésimos acima deles.
AUREA_JNI jint AUREA_FN(nativeProxyStatus)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const ProxyStatus s = c->engine.proxy_status(static_cast<u64>(layer));
    return static_cast<jint>(static_cast<u32>(s.state) | (static_cast<u32>(s.progress * 1000.0f + 0.5f) << 8));
}

AUREA_JNI jboolean AUREA_FN(nativeRegenerateProxy)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.regenerate_proxy(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCancelProxy)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.cancel_proxy(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

/// Bytes da mídia otimizada em disco (percorre a pasta: fora da main thread).
AUREA_JNI jlong AUREA_FN(nativeProxyCacheBytes)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.proxy_cache_bytes()) : 0;
}

/// Apaga a mídia otimizada; devolve os bytes liberados.
AUREA_JNI jlong AUREA_FN(nativeClearProxyCache)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.clear_proxy_cache()) : 0;
}

namespace {
// 1.0.6: TAB/quebra de linha num campo partiam a linha (face fantasma, chave
// repetida no navegador de fontes). O FontManager já limpa os nomes; aqui o
// formato da linha se defende sozinho (caminho incluído).
std::string font_field(std::string s) {
    for (char& ch : s) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
    return s;
}
std::string font_line(const aurea::text::FontEntry& e) {
    // Omega conteúdo (área 06): + categoria e escritas (bits) no fim da linha.
    return font_field(e.family) + "\t" + font_field(e.style) + "\t" + std::to_string(e.weight) + "\t" + (e.italic ? "1" : "0") + "\t" + font_field(e.path) + "\t" + (e.imported ? "1" : "0")
         + "\t" + std::to_string(static_cast<unsigned>(e.category)) + "\t" + std::to_string(e.scripts);
}
} // namespace

/// Fontes (uma por linha: família, estilo, peso, itálico, caminho, importada).
AUREA_JNI jstring AUREA_FN(nativeListFonts)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::string out;
    for (const auto& e : c->engine.list_fonts()) { out += font_line(e); out += '\n'; }
    return utf_string(env, out.c_str());
}

AUREA_JNI jstring AUREA_FN(nativeImportFont)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return nullptr;
    const char* p = utf_chars(env, path);
    auto r = c->engine.import_font(p);
    utf_release(env, path, p);
    return r.ok() ? utf_string(env, font_line(*r).c_str()) : nullptr;
}

AUREA_JNI jint AUREA_FN(nativeImportColorLut)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return static_cast<jint>(Errc::InvalidArgument);
    const char* p = utf_chars(env, path);
    if (!p) return static_cast<jint>(Errc::OutOfMemory);
    const Status result = c->engine.import_color_lut(static_cast<u64>(layer), static_cast<u32>(effect), p);
    utf_release(env, path, p);
    return result.raw();
}
AUREA_JNI jstring AUREA_FN(nativeColorLutName)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    const auto name = c ? c->engine.color_lut_name(layer, effect) : std::string{};
    return utf_string(env, name.c_str());
}

// --- Efeitos de parte 3D (Animar parte, Esconder partes, Trocar textura) -----
AUREA_JNI jint AUREA_FN(nativeAddPartEffect)(JNIEnv*, jclass, jlong handle, jlong layer, jint type, jint part) {
    NativeContext* c = ctx_of(handle);
    if (!c || part < 0) return -1;
    const auto id = c->engine.add_part_effect(static_cast<u64>(layer), static_cast<u32>(type), static_cast<u32>(part));
    return id.ok() ? static_cast<jint>(*id) : -1;
}
AUREA_JNI jboolean AUREA_FN(nativeSetEffectImage)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return JNI_FALSE;
    const char* p = utf_chars(env, path);
    if (!p) return JNI_FALSE;
    const bool ok = c->engine.set_effect_image(static_cast<u64>(layer), static_cast<u32>(effect), p).ok();
    utf_release(env, path, p);
    return ok ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jstring AUREA_FN(nativeEffectImageName)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effect) {
    NativeContext* c = ctx_of(handle);
    const auto name = c ? c->engine.effect_image_name(static_cast<u64>(layer), static_cast<u32>(effect)) : std::string{};
    return utf_string(env, name.c_str());
}
AUREA_JNI jobjectArray AUREA_FN(nativeModelPartNames)(JNIEnv* env, jclass, jlong handle, jlong layer, jboolean includeJoints) {
    NativeContext* c = ctx_of(handle);
    const auto names = c ? c->engine.model_part_names(static_cast<u64>(layer), includeJoints == JNI_TRUE) : std::vector<std::string>{};
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(names.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(names.size()); ++i) {
        jstring s = utf_string(env, names[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextFont)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring family, jint weight,
                                              jboolean italic, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !family || !path) return JNI_FALSE;
    const char* fa = utf_chars(env, family);
    const char* pa = utf_chars(env, path);
    const bool ok = c->engine.set_text_font(static_cast<u64>(layer), fa, static_cast<u32>(weight), italic == JNI_TRUE, pa);
    utf_release(env, family, fa);
    utf_release(env, path, pa);
    return ok ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextStyle)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray in) {
    NativeContext* c = ctx_of(handle);
    if (!c || !in || env->GetArrayLength(in) < 18) return JNI_FALSE;
    // 20 = entrelinha e tracking; 21 = ordem preenchimento/contorno (v70); 22 = mistura entre caracteres.
    const jsize len = env->GetArrayLength(in);
    const u32 n = len >= 22 ? 22 : len >= 21 ? 21 : len >= 20 ? 20 : 18;
    f32 v[22]{};
    env->GetFloatArrayRegion(in, 0, n, v);
    return c->engine.set_text_style(static_cast<u64>(layer), v, n) ? JNI_TRUE : JNI_FALSE;
}

// 0.4.6: caminho de movimento curvo — tangentes do keyframe e o caminho avaliado.
AUREA_JNI jboolean AUREA_FN(nativeSetPositionTangents)(JNIEnv* env, jclass, jlong handle, jlong layer, jlong time, jfloatArray in) {
    NativeContext* c = ctx_of(handle);
    if (!c || !in || env->GetArrayLength(in) < 6) return JNI_FALSE;
    f32 v[6]{};
    env->GetFloatArrayRegion(in, 0, 6, v);
    return c->engine.set_position_tangents(static_cast<u64>(layer), static_cast<i64>(time), v) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryPositionPath)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<f32> buf(2 + 600 * 2 + 256 * 7);
    const u32 n = c->engine.query_position_path(static_cast<u64>(layer), buf.data(), static_cast<u32>(buf.size()));
    if (n == 0) return nullptr;
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(n));
    if (out) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n), buf.data());
    return out;
}

// 0.4.6: repetir o vídeo além do fim da fonte.
AUREA_JNI jboolean AUREA_FN(nativeSetLayerMediaLoop)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_media_loop(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

// 0.5.2: preenchimento com textura do texto (Engine::set_text_texture, 17 valores;
// a consulta devolve 18: o último = há imagem da galeria).
AUREA_JNI jboolean AUREA_FN(nativeSetTextTexture)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray in) {
    NativeContext* c = ctx_of(handle);
    if (!c || !in || env->GetArrayLength(in) < static_cast<jsize>(kTextTextureValues)) return JNI_FALSE;
    f32 v[kTextTextureValues]{};
    env->GetFloatArrayRegion(in, 0, kTextTextureValues, v);
    return c->engine.set_text_texture(static_cast<u64>(layer), v, kTextTextureValues) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryTextTexture)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    f32 v[kTextTextureValues + 1]{};
    if (!c || !c->engine.query_text_texture(static_cast<u64>(layer), v, kTextTextureValues + 1)) return nullptr;
    jfloatArray out = env->NewFloatArray(kTextTextureValues + 1);
    if (out) env->SetFloatArrayRegion(out, 0, kTextTextureValues + 1, v);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextTextureImage)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return JNI_FALSE;
    const char* p = utf_chars(env, path);
    if (!p) return JNI_FALSE;
    const bool ok = c->engine.set_text_texture_image(static_cast<u64>(layer), p).ok();
    utf_release(env, path, p);
    return ok ? JNI_TRUE : JNI_FALSE;
}

// 0.4.6: texto dinâmico — {ligado, de, até, casas, separador, curva, x1, y1, x2, y2}.
AUREA_JNI jboolean AUREA_FN(nativeSetTextDynamic)(JNIEnv* env, jclass, jlong handle, jlong layer, jdoubleArray in) {
    NativeContext* c = ctx_of(handle);
    if (!c || !in || env->GetArrayLength(in) < static_cast<jsize>(kTextDynamicValues)) return JNI_FALSE;
    f64 v[kTextDynamicValues]{};
    env->GetDoubleArrayRegion(in, 0, kTextDynamicValues, v);
    return c->engine.set_text_dynamic(static_cast<u64>(layer), v) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jdoubleArray AUREA_FN(nativeQueryTextDynamic)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    f64 v[kTextDynamicValues]{};
    if (!c || !c->engine.query_text_dynamic(static_cast<u64>(layer), v)) return nullptr;
    jdoubleArray out = env->NewDoubleArray(kTextDynamicValues);
    if (out) env->SetDoubleArrayRegion(out, 0, kTextDynamicValues, v);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeQueryTextStyle)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 18) return JNI_FALSE;
    const jsize len = env->GetArrayLength(out);
    const u32 n = len >= 22 ? 22 : len >= 21 ? 21 : len >= 20 ? 20 : 18;
    f32 v[22]{};
    if (!c->engine.query_text_style(static_cast<u64>(layer), v, n)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, n, v);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextSpan)(JNIEnv*, jclass, jlong handle, jlong layer, jint start, jint end, jboolean hasColor,
                                              jfloat r, jfloat g, jfloat b, jint weight, jfloat scale) {
    NativeContext* c = ctx_of(handle);
    return c && start >= 0 && end > start
                   && c->engine.set_text_span(static_cast<u64>(layer), static_cast<u32>(start), static_cast<u32>(end), hasColor == JNI_TRUE,
                                              Vec4{r, g, b, 1.0f}, static_cast<u32>(std::max(0, weight)), scale)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeClearTextSpans)(JNIEnv*, jclass, jlong handle, jlong layer, jint start, jint end) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.clear_text_spans(static_cast<u64>(layer), static_cast<u32>(std::max(0, start)), static_cast<u32>(std::max(0, end)))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jstring AUREA_FN(nativeLayerMediaPath)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const std::string p = c->engine.layer_media_path(static_cast<u64>(layer));
    return p.empty() ? nullptr : utf_string(env, p.c_str());
}

// =============================================================================
// Substituir mídia, informações da mídia e arquivo do projeto (EngineMedia.cpp,
// ProjectPackage.cpp).
// =============================================================================
AUREA_JNI jlong AUREA_FN(nativeReplaceLayerVideo)(JNIEnv* env, jclass, jlong handle, jlong layer, jstring source,
                                                jstring name, jboolean verifyUpgrade) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    VideoImport request;
    request.sourcePath = to_string(env, source);
    request.displayName = to_string(env, name);
    const Result<u64> r = c->engine.replace_layer_video(static_cast<u64>(layer), request, verifyUpgrade == JNI_TRUE);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeReplaceLayerImage)(JNIEnv* env, jclass, jlong handle, jlong layer, jobject rgba, jint width,
                                                  jint height, jstring name, jstring source, jint orientation) {
    NativeContext* c = ctx_of(handle);
    if (!c || width <= 0 || height <= 0) return -static_cast<jlong>(Errc::InvalidArgument);
    const auto* pixels = pod_buffer<const u8>(env, rgba, static_cast<jlong>(width) * height * 4);
    if (!pixels) return -static_cast<jlong>(Errc::InvalidArgument);
    const std::string n = to_string(env, name);
    const std::string src = to_string(env, source);
    const Result<u64> r = c->engine.replace_layer_image(static_cast<u64>(layer), pixels, static_cast<u32>(width),
                                                        static_cast<u32>(height), n.c_str(), src.c_str(),
                                                        orientation >= 1 && orientation <= 8 ? static_cast<u8>(orientation) : u8{1});
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

#if defined(__ANDROID__)
AUREA_JNI jlong AUREA_FN(nativeReplaceLayerBitmap)(JNIEnv* env, jclass, jlong handle, jlong layer, jobject bitmap,
                                                   jstring name, jstring source, jint orientation) {
    NativeContext* c = ctx_of(handle);
    if (!c || !bitmap) return -static_cast<jlong>(Errc::InvalidArgument);
    AndroidBitmapInfo info{};
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || !info.width || !info.height)
        return -static_cast<jlong>(Errc::InvalidArgument);
    const std::string display = to_string(env, name);
    const std::string src = to_string(env, source);
    void* pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS)
        return -static_cast<jlong>(Errc::OutOfMemory);
    struct BitmapLock {
        JNIEnv* env;
        jobject bitmap;
        ~BitmapLock() { AndroidBitmap_unlockPixels(env, bitmap); }
    } lock{env, bitmap};
    const auto result = c->engine.replace_layer_image(static_cast<u64>(layer), static_cast<const u8*>(pixels),
        info.width, info.height, display.c_str(), src.c_str(),
        orientation >= 1 && orientation <= 8 ? static_cast<u8>(orientation) : u8{1}, info.stride);
    return result.ok() ? static_cast<jlong>(*result) : -static_cast<jlong>(result.status().code());
}
#endif

AUREA_JNI jstring AUREA_FN(nativeLayerSourcePath)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const std::string p = c->engine.layer_source_path(static_cast<u64>(layer));
    return p.empty() ? nullptr : utf_string(env, p.c_str());
}

namespace {
jobjectArray string_array(JNIEnv* env, const std::vector<std::string>& items) {
    jclass cls = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(items.size()), cls, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(items.size()); ++i) {
        jstring s = utf_string(env, items[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}
} // namespace

/// Mídias de um `.aurea` fechado: 4 strings por mídia (gravado, legível, nome,
/// tipo). null = o projeto não abre.
AUREA_JNI jobjectArray AUREA_FN(nativeProjectFileMedia)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<package::MediaRef> refs;
    if (!c->engine.project_file_media(to_string(env, path).c_str(), refs).ok()) return nullptr;
    std::vector<std::string> flat;
    for (const auto& m : refs) {
        flat.push_back(m.stored);
        flat.push_back(m.resolved);
        flat.push_back(m.name);
        flat.push_back(std::to_string(static_cast<int>(m.kind)));
    }
    return string_array(env, flat);
}

/// 1.0.8 (erro 18): troca, num `.aurea` FECHADO, o caminho gravado de cada
/// mídia pelo arquivo novo dentro do app (pares gravado, novo). É a migração
/// das mídias guardadas por URI `content://` para cópias do app antes de
/// abrir o projeto. Devolve quantas religou, ou −Errc.
AUREA_JNI jint AUREA_FN(nativeRelinkProjectFileMedia)(JNIEnv* env, jclass, jlong handle, jstring path, jobjectArray pairs) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path || !pairs) return -static_cast<jint>(Errc::InvalidArgument);
    const jsize n = env->GetArrayLength(pairs);
    std::vector<std::pair<std::string, std::string>> map;
    for (jsize i = 0; i + 1 < n; i += 2) {
        auto* from = static_cast<jstring>(env->GetObjectArrayElement(pairs, i));
        auto* to = static_cast<jstring>(env->GetObjectArrayElement(pairs, i + 1));
        if (from && to) map.emplace_back(to_string(env, from), to_string(env, to));
        if (from) env->DeleteLocalRef(from);
        if (to) env->DeleteLocalRef(to);
    }
    if (map.empty()) return 0;
    u32 relinked = 0;
    const Status s = package::relink_media(to_string(env, path), map, &relinked);
    return s.ok() ? static_cast<jint>(relinked) : -static_cast<jint>(s.raw());
}

/// Plugins instalados que um `.aurea` fechado usa: 3 strings por plugin (id, versão, pasta).
AUREA_JNI jobjectArray AUREA_FN(nativeProjectFilePlugins)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<package::PluginFile> plugins;
    if (!c->engine.project_file_plugins(to_string(env, path).c_str(), plugins).ok()) return nullptr;
    std::vector<std::string> flat;
    for (const auto& p : plugins) { flat.push_back(p.id); flat.push_back(p.version); flat.push_back(p.directory); }
    return string_array(env, flat);
}

// --- Armazenamento (0.5.2, EngineStorage.cpp) --------------------------------
// A regra de o que pode sair do disco é do motor; o Kotlin só passa as pastas
// do app e apaga o que voltar, pela porta do motor (que confere de novo).
namespace {
Engine::MediaStorageRequest storage_request(JNIEnv* env, jstring projects, jobjectArray deleted, jobjectArray roots,
                                            jobjectArray keep, jobjectArray skip) {
    Engine::MediaStorageRequest r;
    r.projectsDirectory = to_string(env, projects);
    r.deleted = jni_string_list(env, deleted);
    r.managedRoots = jni_string_list(env, roots);
    r.keepRoots = jni_string_list(env, keep);
    r.skipProjects = jni_string_list(env, skip);   // quarentena (ProjectGuard): nunca lidos
    return r;
}
} // namespace

/// Apagar projetos: [bloqueado (0/1), bytes, ilegíveis, caminhos…]. null = sem motor.
AUREA_JNI jobjectArray AUREA_FN(nativeMediaReleasePlan)(JNIEnv* env, jclass, jlong handle, jstring projects,
                                                        jobjectArray deleted, jobjectArray roots, jobjectArray keep,
                                                        jobjectArray skip, jboolean editorOpen) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    Engine::MediaStorageRequest r = storage_request(env, projects, deleted, roots, keep, skip);
    r.editorOpen = editorOpen == JNI_TRUE;
    storage::ReleasePlan plan;
    const Status s = c->engine.media_release_plan(r, plan);
    std::vector<std::string> flat{(plan.blocked || !s.ok()) ? "1" : "0", std::to_string(plan.bytes), std::to_string(plan.unreadable)};
    if (s.ok() && !plan.blocked) flat.insert(flat.end(), plan.paths.begin(), plan.paths.end());
    return string_array(env, flat);
}

/// Tela de armazenamento: [bloqueado, bytes usados, arquivos usados, bytes órfãos,
/// arquivos órfãos, ilegíveis, órfãos…]. `minAgeSeconds`/`anyFile`: ver MediaStorage.hpp.
AUREA_JNI jobjectArray AUREA_FN(nativeMediaStorageScan)(JNIEnv* env, jclass, jlong handle, jstring projects,
                                                        jobjectArray roots, jobjectArray keep, jobjectArray skip,
                                                        jlong minAgeSeconds, jboolean anyFile) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    Engine::MediaStorageRequest r = storage_request(env, projects, nullptr, roots, keep, skip);
    r.minAgeSeconds = static_cast<u64>(std::max<jlong>(0, minAgeSeconds));
    r.anyFile = anyFile == JNI_TRUE;
    storage::ScanResult scan;
    const Status s = c->engine.media_storage_scan(r, scan);
    const bool blocked = scan.blocked || !s.ok();
    std::vector<std::string> flat{blocked ? "1" : "0", std::to_string(scan.referencedBytes), std::to_string(scan.referencedFiles),
                                  std::to_string(scan.orphanBytes), std::to_string(scan.orphanFiles), std::to_string(scan.unreadable)};
    if (!blocked) flat.insert(flat.end(), scan.orphans.begin(), scan.orphans.end());
    return string_array(env, flat);
}

/// Apaga só o que continua dentro das pastas de mídia do app: [bytes, arquivos, recusados].
AUREA_JNI jlongArray AUREA_FN(nativeRemoveManagedMedia)(JNIEnv* env, jclass, jlong handle, jobjectArray paths,
                                                        jobjectArray roots, jobjectArray keep) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const storage::RemoveResult r = c->engine.remove_managed_media(jni_string_list(env, paths), jni_string_list(env, roots),
                                                                   jni_string_list(env, keep));
    jlongArray out = env->NewLongArray(3);
    if (!out) return nullptr;
    const jlong values[3] = {static_cast<jlong>(r.bytes), static_cast<jlong>(r.files), static_cast<jlong>(r.refused)};
    env->SetLongArrayRegion(out, 0, 3, values);
    return out;
}

/// "Limpar PreRender" da tela de armazenamento. false = um PreRender está gravando.
AUREA_JNI jboolean AUREA_FN(nativeClearPreRenderCache)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.clear_prerender_cache() ? JNI_TRUE : JNI_FALSE;
}

// --- Quadros soltos de sequência (storage::plan_frame_folder) ------------------
// O Kotlin lê a chave de cada URI escolhida pelo descritor (nada é gravado),
// pede o plano, copia só quando não há pasta pronta e entrega a cópia.

/// Chave do conteúdo (MediaStorage) de um descritor aberto: [hash, bytes]; null = ilegível.
/// O descritor continua do Kotlin (é lido por uma cópia dele).
AUREA_JNI jlongArray AUREA_FN(nativeContentKeyFd)(JNIEnv* env, jclass, jint fd) {
    const int own = fd >= 0 ? ::dup(fd) : -1;
    if (own < 0) return nullptr;
    std::FILE* f = ::fdopen(own, "rb");
    if (!f) { ::close(own); return nullptr; }
    u64 hash = 0, bytes = 0;
    const Status s = storage::stream_content_key(f, hash, bytes);
    std::fclose(f);
    if (!s.ok()) return nullptr;
    jlongArray out = env->NewLongArray(2);
    if (!out) return nullptr;
    const jlong values[2] = {static_cast<jlong>(hash), static_cast<jlong>(bytes)};
    env->SetLongArrayRegion(out, 0, 2, values);
    return out;
}

// --- Lixeira de projetos (1.2.5, project/ProjectTrash.hpp) ---------------------
// A regra (o que anda com o projeto, o prazo de 30 dias, o nome livre ao
// restaurar) é do motor; o Kotlin só passa as pastas e mostra.
namespace {
void flat_trash_entry(const storage::trash::Entry& e, std::vector<std::string>& out) {
    out.push_back(e.id);
    out.push_back(e.directory);
    out.push_back(e.projectFile);
    out.push_back(e.originalPath);
    out.push_back(e.thumbnail);
    out.push_back(e.metaFile);
    out.push_back(std::to_string(e.deletedAt));
    out.push_back(std::to_string(e.expiresAt));
    out.push_back(std::to_string(e.bytes));
}
} // namespace

/// Move o projeto para a lixeira: a entrada (9 campos, ver flat_trash_entry); null = falhou.
AUREA_JNI jobjectArray AUREA_FN(nativeTrashMove)(JNIEnv* env, jclass, jstring project, jstring thumbs, jstring trash,
                                                 jlong nowSeconds) {
    storage::trash::Entry e;
    if (!storage::trash::move_to_trash(to_string(env, project), to_string(env, thumbs), to_string(env, trash),
                                       static_cast<i64>(nowSeconds), e).ok())
        return nullptr;
    std::vector<std::string> flat;
    flat_trash_entry(e, flat);
    return string_array(env, flat);
}

/// As entradas da lixeira, a mais recente primeiro: 9 campos por entrada.
AUREA_JNI jobjectArray AUREA_FN(nativeTrashList)(JNIEnv* env, jclass, jstring trash) {
    std::vector<storage::trash::Entry> all;
    (void)storage::trash::list(to_string(env, trash), all);
    std::vector<std::string> flat;
    flat.reserve(all.size() * 9);
    for (const auto& e : all) flat_trash_entry(e, flat);
    return string_array(env, flat);
}

/// Restaura a entrada: o caminho do `.aurea` restaurado; null = falhou.
AUREA_JNI jstring AUREA_FN(nativeTrashRestore)(JNIEnv* env, jclass, jstring trash, jstring id, jstring thumbs) {
    std::string restored;
    if (!storage::trash::restore(to_string(env, trash), to_string(env, id), to_string(env, thumbs), restored).ok())
        return nullptr;
    return utf_string(env, restored.c_str());
}

/// Apaga a entrada de vez: os bytes liberados; -1 = falhou (não era entrada).
AUREA_JNI jlong AUREA_FN(nativeTrashRemove)(JNIEnv* env, jclass, jstring trash, jstring id) {
    u64 freed = 0;
    if (!storage::trash::remove(to_string(env, trash), to_string(env, id), &freed).ok()) return -1;
    return static_cast<jlong>(freed);
}

/// [erro (0 = ok), reaproveitada (1/0), pasta, cópia (.parcial; vazia quando reaproveitada)].
AUREA_JNI jobjectArray AUREA_FN(nativePlanSequenceFrames)(JNIEnv* env, jclass, jlong handle, jobjectArray names,
                                                          jlongArray hashes, jlongArray sizes) {
    NativeContext* c = ctx_of(handle);
    if (!c || !names || !hashes || !sizes) return nullptr;
    const std::vector<std::string> list = jni_string_list(env, names);
    const jsize n = env->GetArrayLength(hashes);
    if (n != env->GetArrayLength(sizes) || static_cast<usize>(n) != list.size()) return nullptr;
    std::vector<jlong> h(static_cast<usize>(n)), b(static_cast<usize>(n));
    env->GetLongArrayRegion(hashes, 0, n, h.data());
    env->GetLongArrayRegion(sizes, 0, n, b.data());
    std::vector<storage::FrameKey> frames(list.size());
    for (usize i = 0; i < list.size(); ++i) frames[i] = {list[i], static_cast<u64>(h[i]), static_cast<u64>(b[i])};
    storage::FrameFolderPlan plan;
    const Status s = c->engine.plan_sequence_frames(frames, plan);
    return string_array(env, {std::to_string(s.ok() ? 0 : static_cast<int>(s.code())), plan.reuse ? "1" : "0",
                              plan.directory, plan.staging});
}

/// Depois da cópia: [erro (0 = ok), reaproveitada (1/0), pasta]. Erro = a cópia já saiu.
AUREA_JNI jobjectArray AUREA_FN(nativeCommitSequenceFrames)(JNIEnv* env, jclass, jlong handle, jstring staging) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::string directory;
    bool reused = false;
    const Status s = c->engine.commit_sequence_frames(to_string(env, staging), directory, reused);
    return string_array(env, {std::to_string(s.ok() ? 0 : static_cast<int>(s.code())), reused ? "1" : "0", directory});
}

/// Cancelou ou falhou no meio da cópia: a `.parcial` sai agora.
AUREA_JNI jboolean AUREA_FN(nativeDiscardSequenceFrames)(JNIEnv* env, jclass, jlong handle, jstring staging) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.discard_sequence_frames(to_string(env, staging)) ? JNI_TRUE : JNI_FALSE;
}

/// `media`: 3 strings por mídia (gravado, legível agora, nome). `library` (1.2.0, F12):
/// [fixado "1"/"0", favorito "1"/"0", tags...]. Devolve [código do erro (0 = ok), incluídas, puladas].
AUREA_JNI jintArray AUREA_FN(nativeExportProjectPackage)(JNIEnv* env, jclass, jstring project, jstring out, jstring title,
                                                         jstring appVersion, jobjectArray media, jobjectArray plugins,
                                                         jobjectArray library) {
    package::LibraryInfo info;
    for (jsize i = 0, count = library ? env->GetArrayLength(library) : 0; i < count; ++i) {
        auto js = static_cast<jstring>(env->GetObjectArrayElement(library, i));
        std::string v = to_string(env, js);
        if (js) env->DeleteLocalRef(js);
        if (i == 0) info.pinned = v == "1";
        else if (i == 1) info.favorite = v == "1";
        else if (!v.empty()) info.tags.push_back(std::move(v));
    }
    std::vector<package::PluginFile> carried;
    for (jsize i = 0, count = plugins ? env->GetArrayLength(plugins) : 0; i + 2 < count; i += 3) {
        const auto text = [&](jsize k) {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(plugins, k));
            std::string v = to_string(env, s);
            if (s) env->DeleteLocalRef(s);
            return v;
        };
        carried.push_back({text(i), text(i + 1), text(i + 2)});
    }
    std::vector<package::MediaFile> files;
    const jsize n = media ? env->GetArrayLength(media) : 0;
    for (jsize i = 0; i + 2 < n; i += 3) {
        package::MediaFile f;
        auto get = [&](jsize k) {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(media, k));
            std::string v = to_string(env, s);
            if (s) env->DeleteLocalRef(s);
            return v;
        };
        f.stored = get(i);
        f.readable = get(i + 1);
        f.name = get(i + 2);
        files.push_back(std::move(f));
    }
    package::ExportResult r;
    const Status s = package::write_package(to_string(env, project), to_string(env, out), to_string(env, title),
                                            to_string(env, appVersion), files, &r, carried, &info);
    const jint vals[3] = {static_cast<jint>(s.code()), static_cast<jint>(r.included), static_cast<jint>(r.skipped)};
    jintArray a = env->NewIntArray(3);
    if (a) env->SetIntArrayRegion(a, 0, 3, vals);
    return a;
}

/// Devolve [código (0 = ok), título, versão do app, religadas, ausentes, fixado, favorito,
/// tags separadas por "\n"] (1.2.0, F12) e, depois, 3 strings por plugin que veio no
/// pacote (id, versão, arquivo extraído).
AUREA_JNI jobjectArray AUREA_FN(nativeImportProjectPackage)(JNIEnv* env, jclass, jstring packageFile, jstring projectOut,
                                                            jstring mediaDir) {
    package::ImportResult r;
    const Status s = package::read_package(to_string(env, packageFile), to_string(env, projectOut), to_string(env, mediaDir), r);
    std::vector<std::string> flat{std::to_string(static_cast<int>(s.code())), r.title, r.appVersion,
                                  std::to_string(r.relinked), std::to_string(r.missing),
                                  r.library.pinned ? "1" : "0", r.library.favorite ? "1" : "0"};
    std::string tags;
    for (const auto& t : r.library.tags) { if (!tags.empty()) tags += '\n'; tags += t; }
    flat.push_back(tags);
    for (const auto& p : r.plugins) { flat.push_back(p.id); flat.push_back(p.version); flat.push_back(p.directory); }
    return string_array(env, flat);
}

/// 1.2.0 (F7): material PBR em ZIP. Devolve [código (0 = ok), quantos materiais] e, por
/// material: nome, normal DirectX ("1"/"0"), os 9 mapas na ordem do PbrMap (albedo, normal,
/// roughness, metallic, ao, height, emissive, opacity, orm; "" = não veio), quantas
/// imagens sem reconhecer e os caminhos delas.
AUREA_JNI jobjectArray AUREA_FN(nativeImportPbrArchive)(JNIEnv* env, jclass, jstring archive, jstring directory) {
    std::vector<aurea::scene3d::PbrMaterialFiles> mats;
    const Status s = aurea::scene3d::import_pbr_archive(to_string(env, archive), to_string(env, directory), mats);
    std::vector<std::string> flat{std::to_string(static_cast<int>(s.code())), std::to_string(mats.size())};
    for (const auto& m : mats) {
        flat.push_back(m.name);
        flat.push_back(m.normalDirectX ? "1" : "0");
        for (const auto& path : m.maps) flat.push_back(path);
        flat.push_back(std::to_string(m.unknown.size()));
        for (const auto& u : m.unknown) flat.push_back(u);
    }
    return string_array(env, flat);
}

AUREA_JNI jobjectArray AUREA_FN(nativeExtractModelArchive)(JNIEnv* env, jclass, jstring archive, jstring directory) {
    std::vector<std::string> files;
    if (!package::extract_model_archive(to_string(env, archive), to_string(env, directory), files).ok()) return nullptr;
    return string_array(env, files);
}

AUREA_JNI jint AUREA_FN(nativeAppendBackupProject)(JNIEnv* env, jclass, jstring backup, jstring project,
                                                  jint index, jint count) {
    return static_cast<jint>(package::append_backup_project(to_string(env, backup), to_string(env, project),
                                                            static_cast<u32>(index), static_cast<u32>(count)).code());
}

AUREA_JNI jobjectArray AUREA_FN(nativeRestoreProjectBackup)(JNIEnv* env, jclass, jstring backup, jstring projects,
                                                           jstring media, jstring batch) {
    package::BackupRestoreResult result;
    const Status s = package::restore_backup(to_string(env, backup), to_string(env, projects), to_string(env, media),
                                              to_string(env, batch), result);
    std::vector<std::string> values{std::to_string(static_cast<int>(s.code())), std::to_string(result.projects)};
    for (const auto& plugin : result.plugins) { values.push_back(plugin.id); values.push_back(plugin.directory); }
    return string_array(env, values);
}

/// Legendas: palavras (texto + [início, fim] em segundos da mídia) e opções.
/// ints = modo, palavras, caracteres, linhas, estilo, destaque, maiúsculas,
/// quebrar nas pausas, tirar vícios; floats = pausa, y, tamanho, cor (rgb).
AUREA_JNI jint AUREA_FN(nativeCreateCaptions)(JNIEnv* env, jclass, jlong handle, jlong layer, jobjectArray texts, jdoubleArray times,
                                             jintArray ints, jfloatArray floats) {
    NativeContext* c = ctx_of(handle);
    if (!c || !texts || !times || !ints || !floats) return -1;
    const jsize n = env->GetArrayLength(texts);
    if (env->GetArrayLength(times) < n * 2 || env->GetArrayLength(ints) < 9 || env->GetArrayLength(floats) < 6) return -1;
    std::vector<f64> t(static_cast<usize>(n) * 2);
    env->GetDoubleArrayRegion(times, 0, n * 2, t.data());
    std::vector<text::CaptionWord> words(static_cast<usize>(n));
    for (jsize i = 0; i < n; ++i) {
        auto js = static_cast<jstring>(env->GetObjectArrayElement(texts, i));
        const char* s = js ? utf_chars(env, js) : nullptr;
        words[static_cast<usize>(i)] = text::CaptionWord{s ? s : "", t[static_cast<usize>(i) * 2], t[static_cast<usize>(i) * 2 + 1]};
        if (s) utf_release(env, js, s);
        if (js) env->DeleteLocalRef(js);
    }
    jint iv[9];
    jfloat fv[6];
    env->GetIntArrayRegion(ints, 0, 9, iv);
    env->GetFloatArrayRegion(floats, 0, 6, fv);
    text::CaptionOptions o;
    o.mode = static_cast<u32>(std::max(0, iv[0]));
    o.maxWords = static_cast<u32>(std::max(1, iv[1]));
    o.maxChars = static_cast<u32>(std::max(4, iv[2]));
    o.maxLines = static_cast<u32>(std::max(1, iv[3]));
    o.style = static_cast<u32>(std::max(0, iv[4]));
    o.highlight = iv[5] != 0;
    o.uppercase = iv[6] != 0;
    o.breakOnPause = iv[7] != 0;
    o.pauseSec = fv[0];
    o.posY = fv[1];
    o.sizeFrac = fv[2];
    o.highlightColor = Vec4{fv[3], fv[4], fv[5], 1.0f};
    if (iv[8] != 0) words = text::remove_filler_words(words);
    auto r = c->engine.create_captions(static_cast<u64>(layer), words, o);
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}

AUREA_JNI jint AUREA_FN(nativeRemoveCaptions)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.remove_captions(static_cast<u64>(layer))) : 0;
}

namespace {
std::string utf8_of(JNIEnv* env, jbyteArray a);
jbyteArray bytes_of(JNIEnv* env, const std::string& s);
}

AUREA_JNI jbyteArray AUREA_FN(nativeTranscribeLocal)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray model, jbyteArray language, jboolean translateEnglish) {
    auto* c = ctx_of(handle); if (!c) return nullptr;
    auto result = c->engine.transcribe_local(static_cast<u64>(layer), utf8_of(env, model), utf8_of(env, language), translateEnglish == JNI_TRUE);
    if (!result) { env->ThrowNew(env->FindClass("java/io/IOException"), std::string(result.status().detail()).c_str()); return nullptr; }
    std::string output;
    for (const auto& word : *result) output += std::to_string(word.start) + "\t" + std::to_string(word.end) + "\t" + word.text + "\n";
    return bytes_of(env, output);
}
// 1.2.0 Biblioteca de edits: a letra cantada da música (linhas inicio\tfim\tpalavra).
AUREA_JNI jbyteArray AUREA_FN(nativeTranscribeLyrics)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray model, jbyteArray language, jbyteArray hint) {
    auto* c = ctx_of(handle); if (!c) return nullptr;
    auto result = c->engine.transcribe_local(static_cast<u64>(layer), utf8_of(env, model), utf8_of(env, language), false, true, utf8_of(env, hint));
    if (!result) { env->ThrowNew(env->FindClass("java/io/IOException"), std::string(result.status().detail()).c_str()); return nullptr; }
    std::string output;
    for (const auto& word : *result) output += std::to_string(word.start) + "\t" + std::to_string(word.end) + "\t" + word.text + "\n";
    return bytes_of(env, output);
}
// 0.4.1: o audio da camada em trechos WAV para as legendas na nuvem (linhas inicio\tfim\tcaminho).
AUREA_JNI jbyteArray AUREA_FN(nativeExportSpeechChunks)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray dir) {
    auto* c = ctx_of(handle); if (!c) return nullptr;
    auto result = c->engine.export_speech_chunks(static_cast<u64>(layer), utf8_of(env, dir));
    if (!result) { env->ThrowNew(env->FindClass("java/io/IOException"), std::string(result.status().detail()).c_str()); return nullptr; }
    return bytes_of(env, *result);
}
AUREA_JNI jint AUREA_FN(nativeCaptionProgress)(JNIEnv*, jclass, jlong handle, jboolean cancel) {
    auto* c = ctx_of(handle); if (!c) return 0;
    if (cancel) c->engine.captionCancelled.store(true);
    return c->engine.captionProgress.load();
}
// 1.0.8: edição automática (relatório JSON; roda numa thread de trabalho do app).
AUREA_JNI jbyteArray AUREA_FN(nativeAutoEdit)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray request) {
    auto* c = ctx_of(handle);
    return bytes_of(env, c ? c->engine.auto_edit(static_cast<u64>(layer), utf8_of(env, request)) : std::string("{\"ok\":false,\"error\":\"engine\"}"));
}
// 1.2.0 Biblioteca de edits: o edit de letra sobre a música (relatório JSON).
AUREA_JNI jbyteArray AUREA_FN(nativeLyricEdit)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray request) {
    auto* c = ctx_of(handle);
    return bytes_of(env, c ? c->engine.lyric_edit(static_cast<u64>(layer), utf8_of(env, request)) : std::string("{\"ok\":false,\"error\":\"engine\"}"));
}
// 01/2027: modelos do editor (Engine::mockup_command): pedido e resposta em JSON.
AUREA_JNI jbyteArray AUREA_FN(nativeMockup)(JNIEnv* env, jclass, jlong handle, jbyteArray request) {
    auto* c = ctx_of(handle);
    return bytes_of(env, c ? c->engine.mockup_command(utf8_of(env, request)) : std::string("{\"ok\":false,\"error\":\"engine\"}"));
}
AUREA_JNI jint AUREA_FN(nativeAutoEditProgress)(JNIEnv*, jclass, jlong handle, jboolean cancel) {
    auto* c = ctx_of(handle); if (!c) return 0;
    if (cancel) c->engine.autoEditCancelled.store(true);
    return c->engine.autoEditProgress.load();
}
AUREA_JNI jbyteArray AUREA_FN(nativeAreaDeepLight)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray request) {
    auto* c = ctx_of(handle);
    return bytes_of(env, c ? c->engine.area_deep_light(static_cast<u64>(layer), utf8_of(env, request))
                           : std::string("{\"ok\":false,\"error\":\"engine\"}"));
}
AUREA_JNI jbyteArray AUREA_FN(nativeDepthScene)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray request) {
    auto* c = ctx_of(handle);
    return bytes_of(env, c ? c->engine.depth_scene(static_cast<u64>(layer), utf8_of(env, request))
                           : std::string("{\"ok\":false,\"error\":\"engine\"}"));
}
AUREA_JNI jint AUREA_FN(nativeAreaDeepLightProgress)(JNIEnv*, jclass, jlong handle, jboolean cancel) {
    auto* c = ctx_of(handle);
    return c ? c->engine.area_deep_light_progress(cancel) : -1;
}
AUREA_JNI jint AUREA_FN(nativeCaptionCount)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.caption_count(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jbyteArray AUREA_FN(nativeCaptionTracks)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle); return bytes_of(env, c ? c->engine.caption_tracks() : "[]");
}
AUREA_JNI jbyteArray AUREA_FN(nativeSaveCaptionBundle)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray name) {
    auto* c = ctx_of(handle); return bytes_of(env, c ? c->engine.save_caption_bundle(static_cast<u64>(layer), utf8_of(env,name)) : "");
}
AUREA_JNI jboolean AUREA_FN(nativeApplyCaptionBundle)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray data) {
    auto* c = ctx_of(handle); return c && c->engine.apply_caption_bundle(static_cast<u64>(layer), utf8_of(env,data));
}
AUREA_JNI jboolean AUREA_FN(nativeEditCaptionTrack)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray command) {
    auto* c = ctx_of(handle); return c && c->engine.edit_caption_track(static_cast<u64>(layer), utf8_of(env, command));
}
AUREA_JNI jlong AUREA_FN(nativeCaptionWordFrame)(JNIEnv*, jclass, jlong handle, jlong layer, jdouble seconds) {
    auto* c = ctx_of(handle);
    return c ? c->engine.caption_word_frame(static_cast<u64>(layer), seconds) : -1;
}

// 0.4.6: opções da legenda em JSON (presets::caption_options_json) — a mesma
// forma nas duas plataformas, com a aparência própria (fonte, cores, fundo).
AUREA_JNI jint AUREA_FN(nativeCreateCaptionsJson)(JNIEnv* env, jclass, jlong handle, jlong layer, jobjectArray texts, jdoubleArray times,
                                                 jbyteArray options) {
    NativeContext* c = ctx_of(handle);
    if (!c || !texts || !times || !options) return -1;
    text::CaptionOptions o;
    bool removeFillers = true;
    if (!presets::parse_caption_options(utf8_of(env, options), o, removeFillers)) return -1;
    const jsize n = env->GetArrayLength(texts);
    if (env->GetArrayLength(times) < n * 2) return -1;
    std::vector<f64> t(static_cast<usize>(n) * 2);
    env->GetDoubleArrayRegion(times, 0, n * 2, t.data());
    std::vector<text::CaptionWord> words(static_cast<usize>(n));
    for (jsize i = 0; i < n; ++i) {
        auto js = static_cast<jstring>(env->GetObjectArrayElement(texts, i));
        const char* s = js ? utf_chars(env, js) : nullptr;
        words[static_cast<usize>(i)] = text::CaptionWord{s ? s : "", t[static_cast<usize>(i) * 2], t[static_cast<usize>(i) * 2 + 1]};
        if (s) utf_release(env, js, s);
        if (js) env->DeleteLocalRef(js);
    }
    if (removeFillers) words = text::remove_filler_words(words);
    auto r = c->engine.create_captions(static_cast<u64>(layer), words, o);
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}
// 0.5.3: legendas da faixa como SRT ou WebVTT (tempos da timeline); vazio = sem faixa.
AUREA_JNI jbyteArray AUREA_FN(nativeCaptionExport)(JNIEnv* env, jclass, jlong handle, jlong layer, jboolean vtt) {
    auto* c = ctx_of(handle); return bytes_of(env, c ? c->engine.caption_export(static_cast<u64>(layer), vtt == JNI_TRUE) : "");
}
AUREA_JNI jbyteArray AUREA_FN(nativeCaptionOptions)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    auto* c = ctx_of(handle); return bytes_of(env, c ? c->engine.caption_options(static_cast<u64>(layer)) : "");
}
AUREA_JNI jboolean AUREA_FN(nativeSetCaptionOptions)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray options) {
    auto* c = ctx_of(handle); if (!c) return JNI_FALSE;
    text::CaptionOptions o; bool removeFillers = true;
    return presets::parse_caption_options(utf8_of(env, options), o, removeFillers) && c->engine.set_caption_options(static_cast<u64>(layer), o);
}
AUREA_JNI jbyteArray AUREA_FN(nativeCaptionTemplates)(JNIEnv* env, jclass) {
    return bytes_of(env, presets::caption_templates_json());
}
AUREA_JNI jbyteArray AUREA_FN(nativeCaptionWithTemplate)(JNIEnv* env, jclass, jbyteArray options, jbyteArray id) {
    return bytes_of(env, presets::caption_with_template(utf8_of(env, options), utf8_of(env, id)));
}
AUREA_JNI jbyteArray AUREA_FN(nativeCaptionPreview)(JNIEnv* env, jclass, jbyteArray options) {
    text::CaptionOptions o; bool removeFillers = true;
    return bytes_of(env, presets::parse_caption_options(utf8_of(env, options), o, removeFillers) ? presets::caption_preview_json(o) : std::string{});
}

/// SRT → "início\tfim\tpalavra" por linha.
AUREA_JNI jstring AUREA_FN(nativeParseSrt)(JNIEnv* env, jclass, jstring srt) {
    if (!srt) return nullptr;
    const char* s = utf_chars(env, srt);
    const std::vector<text::CaptionWord> w = text::parse_srt(s ? s : "");
    if (s) utf_release(env, srt, s);
    std::string out;
    char buf[64];
    for (const text::CaptionWord& x : w) {
        std::snprintf(buf, sizeof buf, "%.3f\t%.3f\t", x.start, x.end);
        out += buf;
        out += x.text;
        out += '\n';
    }
    return utf_string(env, out.c_str());
}

/// Vícios de linguagem: o mesmo critério do motor, para a transcrição marcar.
AUREA_JNI jboolean AUREA_FN(nativeIsFillerWord)(JNIEnv* env, jclass, jstring word) {
    if (!word) return JNI_FALSE;
    const char* s = utf_chars(env, word);
    const bool f = s && text::is_filler_word(s);
    if (s) utf_release(env, word, s);
    return f ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryTextAnimators)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<f32> v(64 * Engine::kTextAnimFloats);
    const u32 n = c->engine.query_text_animators(static_cast<u64>(layer), v.data(), static_cast<u32>(v.size()));
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(n * Engine::kTextAnimFloats));
    if (out && n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n * Engine::kTextAnimFloats), v.data());
    return out;
}

AUREA_JNI jfloatArray AUREA_FN(nativeTextAnimatorFields)(JNIEnv* env, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    if (!c || index < 0) return nullptr;
    std::vector<f32> v(text::kTextAnimatorFieldCount);
    if (c->engine.query_text_animator_fields(static_cast<u64>(layer), static_cast<u32>(index), v.data(), static_cast<u32>(v.size())) == 0) return nullptr;
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(v.size()));
    if (out) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextAnimatorField)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint field, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && field >= 0 && c->engine.set_text_animator_field(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(field), value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeTextAnimValues)(JNIEnv* env, jclass, jlong handle, jlong layer, jint index, jintArray keys) {
    NativeContext* c = ctx_of(handle);
    if (!c || index < 0 || !keys) return nullptr;
    const jsize n = env->GetArrayLength(keys);
    std::vector<u32> list(static_cast<usize>(n));
    if (n > 0) env->GetIntArrayRegion(keys, 0, n, reinterpret_cast<jint*>(list.data()));
    std::vector<f32> v(static_cast<usize>(n) * 2);
    if (n > 0) (void)c->engine.query_text_anim_values(static_cast<u64>(layer), static_cast<u32>(index), list.data(), static_cast<u32>(n), v.data());
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(v.size()));
    if (out && n > 0) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}

AUREA_JNI jint AUREA_FN(nativeAddTextSelector)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint type) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && type >= 0 ? c->engine.add_text_selector(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(type)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveTextSelector)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint selector) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && selector >= 0 && c->engine.remove_text_selector(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(selector)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeAddTextAnimator)(JNIEnv*, jclass, jlong handle, jlong layer, jint props) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.add_text_animator(static_cast<u64>(layer), static_cast<u32>(props)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveTextAnimator)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.remove_text_animator(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeDuplicateTextAnimator)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 ? c->engine.duplicate_text_animator(static_cast<u64>(layer), static_cast<u32>(index)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveTextAnimator)(JNIEnv*, jclass, jlong handle, jlong layer, jint from, jint to) {
    NativeContext* c = ctx_of(handle);
    return c && from >= 0 && to >= 0 && c->engine.move_text_animator(static_cast<u64>(layer), static_cast<u32>(from), static_cast<u32>(to)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextAnimator)(JNIEnv* env, jclass, jlong handle, jlong layer, jint index, jfloatArray in) {
    NativeContext* c = ctx_of(handle);
    if (!c || !in || index < 0 || env->GetArrayLength(in) < static_cast<jsize>(Engine::kTextAnimFloats)) return JNI_FALSE;
    f32 v[Engine::kTextAnimFloats];
    env->GetFloatArrayRegion(in, 0, Engine::kTextAnimFloats, v);
    return c->engine.set_text_animator(static_cast<u64>(layer), static_cast<u32>(index), v) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextAnimParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && param >= 0
                   && c->engine.set_text_anim_param(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(param), value)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleTextAnimKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint param) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && param >= 0
                   && c->engine.toggle_text_anim_key(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(param))
               ? JNI_TRUE : JNI_FALSE;
}

// 1.1.5, animações prontas do texto (text/TextMotion.hpp).
/// Catálogo: por animação, 5 floats (categoria, base, aleatório, saída, 0) e 8 × 4 (nome, mínimo, máximo, padrão).
AUREA_JNI jfloatArray AUREA_FN(nativeTextMotionCatalog)(JNIEnv* env, jclass) {
    std::vector<f32> v;
    for (u32 id = 1; id <= text::motion_count(); ++id) {
        const text::MotionSpec* s = text::motion_spec(id);
        for (f32 x : {static_cast<f32>(s->category), static_cast<f32>(s->basedOn), s->random ? 1.0f : 0.0f, s->out ? 1.0f : 0.0f, 0.0f}) v.push_back(x);
        for (const text::MotionParam& p : s->params) for (f32 x : {static_cast<f32>(p.label), p.min, p.max, p.value}) v.push_back(x);
    }
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(v.size()));
    if (out) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeTextMotionSample)(JNIEnv* env, jclass, jint motion, jfloat progress, jfloatArray out) {
    constexpr u32 n = text::kMotionSampleLetters * text::kMotionSampleFloats;
    f32 v[n];
    if (motion < 0 || !out || env->GetArrayLength(out) < static_cast<jsize>(n) || text::motion_sample(static_cast<u32>(motion), progress, v, n) == 0) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n), v);
    return JNI_TRUE;
}

AUREA_JNI jint AUREA_FN(nativeApplyTextMotion)(JNIEnv*, jclass, jlong handle, jlong layer, jint motion, jint replace) {
    NativeContext* c = ctx_of(handle);
    return c && motion > 0 ? c->engine.apply_text_motion(static_cast<u64>(layer), static_cast<u32>(motion), replace) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeResetTextMotion)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.reset_text_motion(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeCopyTextMotions)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.copy_text_motions(static_cast<u64>(layer), index)) : 0;
}

AUREA_JNI jint AUREA_FN(nativePasteTextMotions)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.paste_text_motions(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeHasTextMotionClipboard)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.has_text_motion_clipboard() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeApplyMotionTextPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && preset >= 0 && c->engine.apply_motion_text_preset(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeApplyTextPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && preset >= 0 && c->engine.apply_text_preset(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

// 0.4.4 Explodir texto: quantas camadas criou (-1 = não deu).
AUREA_JNI jint AUREA_FN(nativeExplodeText)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode, jboolean keepOriginal) {
    NativeContext* c = ctx_of(handle);
    if (!c || mode < 0) return -1;
    auto r = c->engine.explode_text(static_cast<u64>(layer), static_cast<u32>(mode), keepOriginal == JNI_TRUE);
    return r ? static_cast<jint>(*r) : -1;
}

// --- Animadores de camada, desfoque por camada e escopo de grupo --------------

/// Animação de texto 3D: 3 modos × Engine::kText3DAnimFloats (nulo = não é texto 3D).
AUREA_JNI jfloatArray AUREA_FN(nativeQueryText3dAnim)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    f32 v[3 * Engine::kText3DAnimFloats] = {};
    if (!c || !c->engine.query_text3d_anim(static_cast<u64>(layer), v)) return nullptr;
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(3 * Engine::kText3DAnimFloats));
    if (out) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(3 * Engine::kText3DAnimFloats), v);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeApplyText3dAnim)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset, jint mode, jint unit,
                                                   jfloat durationSec, jfloat staggerMs) {
    NativeContext* c = ctx_of(handle);
    return c && mode >= 0 && unit >= 0
                   && c->engine.apply_text3d_anim(static_cast<u64>(layer), preset, static_cast<u32>(mode), static_cast<u32>(unit),
                                                  durationSec, staggerMs)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryLayerAnimators)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<f32> v(32 * Engine::kLayerAnimFloats);
    const u32 n = c->engine.query_layer_animators(static_cast<u64>(layer), v.data(), static_cast<u32>(v.size()));
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(n * Engine::kLayerAnimFloats));
    if (out && n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n * Engine::kLayerAnimFloats), v.data());
    return out;
}

AUREA_JNI jint AUREA_FN(nativeAddLayerAnimator)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.add_layer_animator(static_cast<u64>(layer)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveLayerAnimator)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.remove_layer_animator(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerAnimator)(JNIEnv* env, jclass, jlong handle, jlong layer, jint index, jfloatArray in) {
    NativeContext* c = ctx_of(handle);
    if (!c || !in || index < 0 || env->GetArrayLength(in) < static_cast<jsize>(Engine::kLayerAnimFloats)) return JNI_FALSE;
    f32 v[Engine::kLayerAnimFloats];
    env->GetFloatArrayRegion(in, 0, Engine::kLayerAnimFloats, v);
    return c->engine.set_layer_animator(static_cast<u64>(layer), static_cast<u32>(index), v) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerAnimParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint param, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && param >= 0
                   && c->engine.set_layer_anim_param(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(param), value)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleLayerAnimKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jint param) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && param >= 0
                   && c->engine.toggle_layer_anim_key(static_cast<u64>(layer), static_cast<u32>(index), static_cast<u32>(param))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeCopyLayerAnimators)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.copy_layer_animators(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jint AUREA_FN(nativePasteLayerAnimators)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const auto v = jlongs(env, ids);
    return static_cast<jint>(c->engine.paste_layer_animators(v.data(), static_cast<u32>(v.size())));
}

AUREA_JNI jint AUREA_FN(nativeLayerAnimatorClipboard)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.layer_animator_clipboard()) : 0;
}

// --- Roto Brush (EngineRoto.cpp) ---------------------------------------------
AUREA_JNI jboolean AUREA_FN(nativeRotoAddStroke)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId,
                                                 jboolean background, jfloat radius, jfloatArray xy, jboolean refine) {
    NativeContext* c = ctx_of(handle);
    if (!c || !xy) return JNI_FALSE;
    const jsize n = env->GetArrayLength(xy);
    std::vector<f32> pts(static_cast<usize>(n));
    if (n > 0) env->GetFloatArrayRegion(xy, 0, n, pts.data());
    return c->engine.roto_add_stroke(static_cast<u64>(layer), static_cast<u32>(effectId), background == JNI_TRUE, radius,
                                     pts.data(), static_cast<u32>(n / 2), false, refine == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}
/// Um toque: a seleção por clique (px da composição).
AUREA_JNI jboolean AUREA_FN(nativeRotoAddClick)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId,
                                                jboolean background, jfloat x, jfloat y) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    const f32 xy[2] = {x, y};
    return c->engine.roto_add_stroke(static_cast<u64>(layer), static_cast<u32>(effectId), background == JNI_TRUE, 6.0f, xy, 1, true)
        ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRotoUndoStroke)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.roto_undo_stroke(static_cast<u64>(layer), static_cast<u32>(effectId)) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRotoPropagate)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId, jboolean freeze) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.roto_propagate(static_cast<u64>(layer), static_cast<u32>(effectId), freeze == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI void AUREA_FN(nativeRotoCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.roto_cancel();
}
AUREA_JNI jboolean AUREA_FN(nativeRotoSetView)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.roto_set_view(static_cast<u64>(layer), static_cast<u32>(effectId), static_cast<u32>(std::max(0, mode))) ? JNI_TRUE : JNI_FALSE;
}
/// [propagados, total, propagando, falhou, traços aqui, traços total,
///  quadro atual pronto, quadros do clipe prontos, quadros do clipe, há traços, válido]
AUREA_JNI jlongArray AUREA_FN(nativeRotoStatus)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    jlong v[11]{};
    if (c) {
        i64 st[8]{}; u32 info[2]{};
        v[10] = c->engine.roto_status(static_cast<u64>(layer), static_cast<u32>(effectId), st, info);
        v[0] = st[0]; v[1] = st[1]; v[2] = st[2]; v[3] = st[3]; v[4] = info[0]; v[5] = info[1];
        v[6] = st[4]; v[7] = st[5]; v[8] = st[6]; v[9] = st[7];
    }
    jlongArray out = env->NewLongArray(11);
    if (out) env->SetLongArrayRegion(out, 0, 11, v);
    return out;
}

// --- AureaEnchance Image 1.0 (EngineImageEnhance.cpp) --------------------------
AUREA_JNI jboolean AUREA_FN(nativeImageEnhanceAvailable)(JNIEnv*, jclass) {
    return Engine::image_enhance_available() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jint AUREA_FN(nativeImageEnhanceStart)(JNIEnv*, jclass, jlong handle, jlong layer, jint scale) {
    NativeContext* c = ctx_of(handle);
    return static_cast<jint>(c ? c->engine.image_enhance_start(static_cast<u64>(layer), static_cast<u32>(std::max<jint>(scale, 0))).raw()
                               : static_cast<i32>(Errc::InvalidState));
}
AUREA_JNI void AUREA_FN(nativeImageEnhanceCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.image_enhance_cancel();
}
/// [estado, erro, progresso em milésimos, camada, escala, largura e altura de
///  entrada, largura e altura de saída, GPU, milissegundos]
AUREA_JNI jlongArray AUREA_FN(nativeImageEnhanceStatus)(JNIEnv* env, jclass, jlong handle) {
    jlong v[11]{};
    if (NativeContext* c = ctx_of(handle)) {
        const ImageEnhanceStatus s = c->engine.image_enhance_status();
        v[0] = s.state; v[1] = static_cast<jlong>(s.error); v[2] = static_cast<jlong>(s.progress * 1000.0f);
        v[3] = static_cast<jlong>(s.layer); v[4] = s.scale; v[5] = s.sourceWidth; v[6] = s.sourceHeight;
        v[7] = s.width; v[8] = s.height; v[9] = s.gpu ? 1 : 0; v[10] = static_cast<jlong>(s.milliseconds);
    }
    jlongArray out = env->NewLongArray(11);
    if (out) env->SetLongArrayRegion(out, 0, 11, v);
    return out;
}
/// RGBA8 reto do original (ou do resultado), do mesmo tamanho; size = [w, h]. Lento: fora da main.
AUREA_JNI jbyteArray AUREA_FN(nativeImageEnhancePreview)(JNIEnv* env, jclass, jlong handle, jboolean enhanced, jint maxSide, jintArray size) {
    NativeContext* c = ctx_of(handle);
    ImagePixels px;
    if (!c || maxSide < 16 || !c->engine.image_enhance_preview(enhanced == JNI_TRUE, static_cast<u32>(maxSide), px)) return nullptr;
    const jint wh[2] = {static_cast<jint>(px.width), static_cast<jint>(px.height)};
    if (!size || env->GetArrayLength(size) < 2) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(px.rgba.size()));
    if (!out) { if (env->ExceptionCheck()) env->ExceptionClear(); return nullptr; }   // sem memória: a prévia some, o app não
    env->SetByteArrayRegion(out, 0, static_cast<jsize>(px.rgba.size()), reinterpret_cast<const jbyte*>(px.rgba.data()));
    env->SetIntArrayRegion(size, 0, 2, wh);
    return out;
}
/// Grava e troca a imagem da camada (um Desfazer). Lento: fora da main.
AUREA_JNI jint AUREA_FN(nativeImageEnhanceApply)(JNIEnv*, jclass, jlong handle, jfloat amount) {
    NativeContext* c = ctx_of(handle);
    return static_cast<jint>(c ? c->engine.image_enhance_apply(std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 1.0f).raw()
                               : static_cast<i32>(Errc::InvalidState));
}
AUREA_JNI void AUREA_FN(nativeImageEnhanceDiscard)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.image_enhance_discard();
}

// --- Remover fundo (EngineBgRemove.cpp, 0.4.5) ---------------------------------
AUREA_JNI jint AUREA_FN(nativeBgRemoveApply)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.bg_remove_apply(static_cast<u64>(layer))) : -1;
}
AUREA_JNI jboolean AUREA_FN(nativeBgRemoveAnalyze)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.bg_remove_analyze(static_cast<u64>(layer), static_cast<u32>(effectId)) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI void AUREA_FN(nativeBgRemoveCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.bg_remove_cancel();
}
/// [analisados, total, analisando, falhou (motivo), quadro atual pronto,
///  quadros do clipe prontos, quadros do clipe, modelo efetivo, válido]
/// válido = 0: o render estava ocupado; a interface mantém o último estado.
AUREA_JNI jlongArray AUREA_FN(nativeBgRemoveStatus)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    jlong v[9]{};
    if (c) {
        i64 st[8]{};
        if (c->engine.bg_remove_status(static_cast<u64>(layer), static_cast<u32>(effectId), st)) {
            for (u32 i = 0; i < 8; ++i) v[i] = st[i];
            v[8] = 1;
        }
    }
    jlongArray out = env->NewLongArray(9);
    if (out) env->SetLongArrayRegion(out, 0, 9, v);
    return out;
}
AUREA_JNI jboolean AUREA_FN(nativeBgRemoveNativeAvailable)(JNIEnv*, jclass) {
    return Engine::bg_remove_native_available() ? JNI_TRUE : JNI_FALSE;
}

// --- Headbop (EngineHeadbop.cpp, 0.5.2) -----------------------------------------
AUREA_JNI jboolean AUREA_FN(nativeHeadbopBegin)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.headbop_begin(static_cast<u64>(layer), static_cast<u32>(effectId)) ? JNI_TRUE : JNI_FALSE;
}
/// Quadros no formato do Motion Capture: [tempo s, pessoa, 33 × (x, y, z, confiança)].
AUREA_JNI jboolean AUREA_FN(nativeHeadbopPushFrames)(JNIEnv* env, jclass, jlong handle, jfloatArray data, jint frames, jfloat aspect) {
    NativeContext* c = ctx_of(handle);
    if (!c || !data || frames <= 0) return JNI_FALSE;
    const jsize n = env->GetArrayLength(data);
    const u32 count = std::min<u32>(static_cast<u32>(frames), static_cast<u32>(n) / (2u + 33u * 4u));
    if (count == 0) return JNI_FALSE;
    std::vector<f32> v(static_cast<usize>(count) * (2u + 33u * 4u));
    env->GetFloatArrayRegion(data, 0, static_cast<jsize>(v.size()), v.data());
    return c->engine.headbop_push_frames(v.data(), count, aspect) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeHeadbopAnalyze)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.headbop_analyze() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI void AUREA_FN(nativeHeadbopCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.headbop_cancel();
}
/// [estado, progresso ×1000, pessoas, BPM ×100, quadros, rig, BPM em uso ×100, fonte da pose, válido].
AUREA_JNI jlongArray AUREA_FN(nativeHeadbopStatus)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    jlong v[9]{};
    if (c) {
        i64 st[8]{};
        if (c->engine.headbop_status(static_cast<u64>(layer), static_cast<u32>(effectId), st)) {
            for (u32 i = 0; i < 8; ++i) v[i] = st[i];
            v[8] = 1;
        }
    }
    jlongArray out = env->NewLongArray(9);
    if (out) env->SetLongArrayRegion(out, 0, 9, v);
    return out;
}
AUREA_JNI jboolean AUREA_FN(nativeHeadbopSetTaps)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId, jdoubleArray times) {
    NativeContext* c = ctx_of(handle);
    if (!c || !times) return JNI_FALSE;
    const jsize n = env->GetArrayLength(times);
    if (n < 2) return JNI_FALSE;
    std::vector<f64> v(static_cast<usize>(n));
    env->GetDoubleArrayRegion(times, 0, n, v.data());
    return c->engine.headbop_set_taps(static_cast<u64>(layer), static_cast<u32>(effectId), v.data(), static_cast<u32>(n)) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jint AUREA_FN(nativeHeadbopBake)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.headbop_bake(static_cast<u64>(layer), static_cast<u32>(effectId))) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerMotionBlurLength)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat factor) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_motion_blur_length(static_cast<u64>(layer), factor) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloat AUREA_FN(nativeQueryLayerMotionBlurLength)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.query_layer_motion_blur_length(static_cast<u64>(layer)) : 1.0f;
}

AUREA_JNI jboolean AUREA_FN(nativeSetAdjustmentScope)(JNIEnv*, jclass, jlong handle, jlong layer, jint scope) {
    NativeContext* c = ctx_of(handle);
    return c && scope >= 0 && c->engine.set_adjustment_scope(static_cast<u64>(layer), static_cast<u32>(scope)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryAdjustmentScope)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.query_adjustment_scope(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeSetAdjustmentTarget)(JNIEnv*, jclass, jlong handle, jlong layer, jlong target, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_adjustment_target(static_cast<u64>(layer), static_cast<u64>(target), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlongArray AUREA_FN(nativeQueryAdjustmentTargets)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::vector<u64> ids;
    if (c) {
        ids.resize(c->engine.query_adjustment_targets(static_cast<u64>(layer), nullptr, 0));
        if (!ids.empty()) ids.resize(c->engine.query_adjustment_targets(static_cast<u64>(layer), ids.data(), static_cast<u32>(ids.size())));
    }
    jlongArray arr = env->NewLongArray(static_cast<jsize>(ids.size()));
    if (arr && !ids.empty()) {
        std::vector<jlong> v(ids.begin(), ids.end());
        env->SetLongArrayRegion(arr, 0, static_cast<jsize>(v.size()), v.data());
    }
    return arr;
}

/// Presets do tipo de efeito (Effect::presets): pares (id estável, nome do motor).
AUREA_JNI jobjectArray AUREA_FN(nativeEffectPresets)(JNIEnv* env, jclass, jlong handle, jint typeId) {
    NativeContext* c = ctx_of(handle);
    std::vector<std::string> flat;
    if (c) {
        for (auto& [id, name] : c->engine.effect_presets(static_cast<u32>(typeId))) {
            flat.push_back(id);
            flat.push_back(name);
        }
    }
    return string_array(env, flat);
}

AUREA_JNI jboolean AUREA_FN(nativeApplyEffectPreset)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && effectId >= 0 && preset >= 0
        && c->engine.apply_effect_preset(static_cast<u64>(layer), static_cast<u32>(effectId), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

// --- Correção de cor no modo de edição (0.3.0, EngineColor.cpp) --------------
AUREA_JNI jint AUREA_FN(nativeEnsureColorGrade)(JNIEnv*, jclass, jlong handle, jlong layer, jint role) {
    NativeContext* c = ctx_of(handle);
    if (!c || role < 1 || role > 3) return -1;
    const u32 id = c->engine.ensure_color_grade(static_cast<u64>(layer), static_cast<u32>(role));
    return id == kInvalidIndex ? -1 : static_cast<jint>(id);
}

AUREA_JNI jboolean AUREA_FN(nativeApplyColorLook)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId, jint look) {
    NativeContext* c = ctx_of(handle);
    return c && effectId >= 0 && c->engine.apply_color_look(static_cast<u64>(layer), static_cast<u32>(effectId), look)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeResetColorGrade)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    return c && effectId >= 0 && c->engine.reset_color_grade(static_cast<u64>(layer), static_cast<u32>(effectId))
        ? JNI_TRUE : JNI_FALSE;
}

/// As miniaturas dos looks (RGBA8 sRGB em sequência) em `out`; `outSize` =
/// largura, altura, quantidade (a 0 é o quadro sem look). Falso = ocupado/sem GPU.
AUREA_JNI jboolean AUREA_FN(nativeRenderColorLooks)(JNIEnv* env, jclass, jlong handle, jint maxDim, jobject out,
                                                    jintArray outSize) {
    NativeContext* c = ctx_of(handle);
    auto* dst = static_cast<u8*>(buffer_ptr(env, out));
    if (!c || !dst || maxDim <= 0) return JNI_FALSE;
    std::vector<u8> rgba;
    u32 w = 0, h = 0, n = 0;
    if (!c->engine.render_color_looks(static_cast<u32>(maxDim), rgba, w, h, n).ok()) return JNI_FALSE;
    if (rgba.empty() || static_cast<jlong>(rgba.size()) > buffer_capacity(env, out)) return JNI_FALSE;
    std::memcpy(dst, rgba.data(), rgba.size());
    if (outSize && env->GetArrayLength(outSize) >= 3) {
        const jint whn[3] = {static_cast<jint>(w), static_cast<jint>(h), static_cast<jint>(n)};
        env->SetIntArrayRegion(outSize, 0, 3, whn);
    }
    return JNI_TRUE;
}

/// Scopes do quadro do cabeçote. `histogram` 1024 (R, G, B, luz × 256);
/// `waveform` colunas×128; `parade` 3×colunas×128; `vectorscope` 128×128.
/// `outSize` = largura, altura e colunas da amostra.
AUREA_JNI jboolean AUREA_FN(nativeComputeScopes)(JNIEnv* env, jclass, jlong handle, jint maxDim, jintArray histogram,
                                                 jshortArray waveform, jshortArray parade, jshortArray vectorscope,
                                                 jintArray outSize) {
    NativeContext* c = ctx_of(handle);
    if (!c || maxDim <= 0 || !histogram || !waveform || !parade || !vectorscope || !outSize) return JNI_FALSE;
    Engine::Scopes s;
    if (!c->engine.compute_scopes(static_cast<u32>(maxDim), s).ok()) return JNI_FALSE;
    if (env->GetArrayLength(histogram) < 1024 || env->GetArrayLength(vectorscope) < 128 * 128
        || env->GetArrayLength(waveform) < static_cast<jsize>(s.waveform.size())
        || env->GetArrayLength(parade) < static_cast<jsize>(s.parade.size()) || env->GetArrayLength(outSize) < 3)
        return JNI_FALSE;
    std::vector<jint> hist(s.histogram.begin(), s.histogram.end());
    env->SetIntArrayRegion(histogram, 0, 1024, hist.data());
    env->SetShortArrayRegion(waveform, 0, static_cast<jsize>(s.waveform.size()), reinterpret_cast<const jshort*>(s.waveform.data()));
    env->SetShortArrayRegion(parade, 0, static_cast<jsize>(s.parade.size()), reinterpret_cast<const jshort*>(s.parade.data()));
    env->SetShortArrayRegion(vectorscope, 0, 128 * 128, reinterpret_cast<const jshort*>(s.vectorscope.data()));
    const jint size[3] = {static_cast<jint>(s.width), static_cast<jint>(s.height), static_cast<jint>(s.columns)};
    env->SetIntArrayRegion(outSize, 0, 3, size);
    return JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetGroupCameraPassThrough)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_group_camera_pass_through(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryGroupCameraPassThrough)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.query_group_camera_pass_through(static_cast<u64>(layer))) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerAcceptsLights)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_accepts_lights(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeSetContentBoundedPlayback)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (auto* c = ctx_of(handle)) c->engine.set_content_bounded_playback(on == JNI_TRUE);
}
AUREA_JNI jlong AUREA_FN(nativeQueryNavigationEnd)(JNIEnv*, jclass, jlong handle) {
    if (auto* c = ctx_of(handle)) return c->engine.query_navigation_end();
    return 0;
}
AUREA_JNI jboolean AUREA_FN(nativeSetLayer3D)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    auto* c = ctx_of(handle);
    return c && c->engine.set_layer_3d(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeEnableLayer3D)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.enable_layer_3d(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryLayerAcceptsLights)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.query_layer_accepts_lights(static_cast<u64>(layer))) : -1;
}

AUREA_JNI jstring AUREA_FN(nativeAddLayersToGroup)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jlong group) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "motor indisponivel");
    const auto v = jlongs(env, ids);
    std::string why;
    const Result<u32> r = c->engine.add_layers_to_group(v.data(), static_cast<u32>(v.size()), static_cast<u64>(group), &why);
    if (r.ok()) return nullptr;
    return utf_string(env, why.empty() ? "nao deu para agrupar" : why.c_str());
}

AUREA_JNI jstring AUREA_FN(nativeRemoveLayerFromGroup)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "motor indisponivel");
    std::string why;
    const Result<u64> r = c->engine.remove_layer_from_group(static_cast<u64>(layer), &why);
    if (r.ok()) return nullptr;
    return utf_string(env, why.empty() ? "nao deu para tirar do grupo" : why.c_str());
}

// =============================================================================
// Presets (JSON em project/Presets.hpp). O texto cruza a fronteira como bytes
// UTF-8 — nada de "modified UTF-8" do NewStringUTF num nome com emoji.
// =============================================================================
namespace {
std::string utf8_of(JNIEnv* env, jbyteArray a) {
    if (!a) return {};
    const jsize n = env->GetArrayLength(a);
    std::string s(static_cast<usize>(n), '\0');
    if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(s.data()));
    return s;
}
jbyteArray bytes_of(JNIEnv* env, const std::string& s) {
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s.size()));
    if (out && !s.empty()) env->SetByteArrayRegion(out, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return out;
}
} // namespace

/// Preset da camada: kind 0 efeitos, 1 texto, 2 animação; parts = TextPresetParts.
/// Nulo = a camada não tem o que salvar desse tipo.
AUREA_JNI jbyteArray AUREA_FN(nativeSavePreset)(JNIEnv* env, jclass, jlong handle, jlong layer, jint kind, jbyteArray name, jint parts) {
    NativeContext* c = ctx_of(handle);
    if (!c || kind < 0 || kind > static_cast<jint>(presets::PresetKind::Animation)) return nullptr;
    const std::string js = c->engine.save_preset(static_cast<u64>(layer), static_cast<presets::PresetKind>(kind), utf8_of(env, name),
                                                 static_cast<u32>(parts));
    return js.empty() ? nullptr : bytes_of(env, js);
}

/// Preset de efeitos com SÓ o efeito `effectId` (id estável da instância) e
/// os keyframes dele. Nulo = camada ou efeito não existe.
AUREA_JNI jbyteArray AUREA_FN(nativeSaveEffectPreset)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId, jbyteArray name) {
    NativeContext* c = ctx_of(handle);
    if (!c || effectId < 0) return nullptr;
    const std::string js = c->engine.save_effect_preset(static_cast<u64>(layer), static_cast<u32>(effectId), utf8_of(env, name));
    return js.empty() ? nullptr : bytes_of(env, js);
}

/// XML de projeto da referência (ou o pacote .zip/.amproj, em bytes) → envelope JSON
/// {"preset", "name", "layer", "mapped", "skipped", "warnings", "error"}.
/// "preset" vazio = nada aproveitável ("error" diz o porquê). Não mexe no projeto.
AUREA_JNI jbyteArray AUREA_FN(nativeImportAlightMotion)(JNIEnv* env, jclass, jlong handle, jbyteArray data) {
    NativeContext* c = ctx_of(handle);
    presets::AlightImportReport report;
    std::string js;
    if (c) js = c->engine.import_alight_motion(utf8_of(env, data), report);
    else report.error = "motor indisponivel";
    return bytes_of(env, presets::alight_import_envelope(js, report));
}

/// Preset (.ffx) ou script (.jsx) do After Effects (Engine::import_ae_file):
/// aplica na camada `layer` (0 = nenhuma; o script pode criar camadas) num
/// passo de desfazer. Devolve o relatório em JSON UTF-8 (ae::report_json):
/// {"ok","kind","effects","keyframes","layers","expressions","animators",
///  "skipped":[{"kind","name","reason","line"}],"notes":[…],"message"}.
AUREA_JNI jbyteArray AUREA_FN(nativeImportAeFile)(JNIEnv* env, jclass, jlong handle, jbyteArray path, jlong layer) {
    NativeContext* c = ctx_of(handle);
    ae::ImportReport report;
    if (c) report = c->engine.import_ae_file(utf8_of(env, path).c_str(), static_cast<u64>(layer));
    else report.message = "motor indisponivel";
    return bytes_of(env, ae::report_json(report));
}

/// O mesmo com os bytes já lidos (content:// lido pela plataforma);
/// `fileName` só serve para a extensão (.ffx/.jsx).
AUREA_JNI jbyteArray AUREA_FN(nativeImportAeData)(JNIEnv* env, jclass, jlong handle, jbyteArray data, jbyteArray fileName, jlong layer,
                                                   jboolean textAnimatorPro) {
    NativeContext* c = ctx_of(handle);
    ae::ImportReport report;
    if (c) report = c->engine.import_ae_data(utf8_of(env, data), utf8_of(env, fileName), static_cast<u64>(layer), textAnimatorPro == JNI_TRUE);
    else report.message = "motor indisponivel";
    return bytes_of(env, ae::report_json(report));
}

AUREA_JNI jbyteArray AUREA_FN(nativeImportAeProjectFile)(JNIEnv* env, jclass, jbyteArray input, jbyteArray output, jbyteArray title) {
    const auto report = Engine::import_ae_project_file(utf8_of(env, input).c_str(),
                                                      utf8_of(env, output).c_str(), utf8_of(env, title).c_str());
    return bytes_of(env, ae::report_json(report));
}

/// Aplica (um passo de desfazer). Nulo = aplicado; senão, o motivo (UTF-8).
AUREA_JNI jbyteArray AUREA_FN(nativeApplyPreset)(JNIEnv* env, jclass, jlong handle, jlong layer, jbyteArray json, jlong duration) {
    NativeContext* c = ctx_of(handle);
    if (!c) return bytes_of(env, "motor indisponivel");
    std::string err;
    if (c->engine.apply_preset(static_cast<u64>(layer), utf8_of(env, json), static_cast<i64>(duration), &err)) return nullptr;
    return bytes_of(env, err.empty() ? std::string("preset nao aplicado") : err);
}

/// Preset de legenda: ints/floats no MESMO layout do nativeCreateCaptions.
AUREA_JNI jbyteArray AUREA_FN(nativeMakeCaptionPreset)(JNIEnv* env, jclass, jbyteArray name, jintArray ints, jfloatArray floats) {
    if (!ints || !floats || env->GetArrayLength(ints) < 9 || env->GetArrayLength(floats) < 6) return nullptr;
    jint iv[9];
    jfloat fv[6];
    env->GetIntArrayRegion(ints, 0, 9, iv);
    env->GetFloatArrayRegion(floats, 0, 6, fv);
    text::CaptionOptions o;
    o.mode = static_cast<u32>(std::clamp(iv[0], 0, 1));
    o.maxWords = static_cast<u32>(std::clamp(iv[1], 1, 20));
    o.maxChars = static_cast<u32>(std::clamp(iv[2], 4, 80));
    o.maxLines = static_cast<u32>(std::clamp(iv[3], 1, 5));
    o.style = static_cast<u32>(std::clamp(iv[4], 0, static_cast<jint>(text::kCaptionStyleCount) - 1));
    o.highlight = iv[5] != 0;
    o.uppercase = iv[6] != 0;
    o.breakOnPause = iv[7] != 0;
    o.pauseSec = std::clamp(fv[0], 0.05f, 5.0f);
    o.posY = std::clamp(fv[1], 0.1f, 0.9f);
    o.sizeFrac = std::clamp(fv[2], 0.01f, 0.3f);
    o.highlightColor = Vec4{std::clamp(fv[3], 0.0f, 1.0f), std::clamp(fv[4], 0.0f, 1.0f), std::clamp(fv[5], 0.0f, 1.0f), 1.0f};
    return bytes_of(env, presets::make_caption_preset(utf8_of(env, name), o, iv[8] != 0));
}

/// Lê um preset de legenda: [modo, palavras, caracteres, linhas, estilo,
/// destaque, maiúsculas, pausas, vícios, pausa s, y, tamanho, r, g, b]. Nulo = inválido.
AUREA_JNI jfloatArray AUREA_FN(nativeParseCaptionPreset)(JNIEnv* env, jclass, jbyteArray json) {
    presets::Preset p;
    if (!presets::parse(utf8_of(env, json), p) || p.kind != presets::PresetKind::Caption) return nullptr;
    const text::CaptionOptions& o = p.caption;
    const f32 v[15] = {static_cast<f32>(o.mode), static_cast<f32>(o.maxWords), static_cast<f32>(o.maxChars), static_cast<f32>(o.maxLines),
                       static_cast<f32>(o.style), o.highlight ? 1.0f : 0.0f, o.uppercase ? 1.0f : 0.0f, o.breakOnPause ? 1.0f : 0.0f,
                       p.removeFillers ? 1.0f : 0.0f, o.pauseSec, o.posY, o.sizeFrac, o.highlightColor.x, o.highlightColor.y, o.highlightColor.z};
    jfloatArray out = env->NewFloatArray(15);
    if (out) env->SetFloatArrayRegion(out, 0, 15, v);
    return out;
}

AUREA_JNI jbyteArray AUREA_FN(nativeMakeCurvePreset)(JNIEnv* env, jclass, jbyteArray name, jint interp, jfloat x1, jfloat y1, jfloat x2, jfloat y2, jint power) {
    const jint i = std::clamp(interp, 0, static_cast<jint>(kLastInterpolation));
    // Curva com parâmetros: o marcador em y2 atravessa (Math.hpp, kEaseParamMarker).
    const bool params = ease_has_params(static_cast<Interpolation>(i)) && y2 == kEaseParamMarker;
    return bytes_of(env, presets::make_curve_preset(utf8_of(env, name), static_cast<Interpolation>(i), std::clamp(x1, 0.0f, 1.0f),
                                                    std::clamp(y1, -2.0f, 3.0f), std::clamp(x2, 0.0f, 1.0f),
                                                    params ? kEaseParamMarker : std::clamp(y2, -2.0f, 3.0f),
                                                    static_cast<u32>(std::clamp(power, 1, 3))));
}

/// Velocidade e influência <-> alças da bézier. `in`/`out`: [x1, y1, x2, y2] ou
/// [velocidade saída, influência saída, velocidade entrada, influência entrada].
AUREA_JNI jfloatArray AUREA_FN(nativeSpeedGraphTangent)(JNIEnv* env, jclass, jfloatArray handles,
    jboolean incoming, jint power, jfloat base, jfloat fraction, jfloat velocity, jboolean editing) {
    if (!handles || env->GetArrayLength(handles) < 4) return nullptr;
    f32 values[4]{};
    env->GetFloatArrayRegion(handles, 0, 4, values);
    if (env->ExceptionCheck() || !speed_graph_tangent(values, incoming, static_cast<u32>(std::max(power, 1)),
                                                     base, fraction, velocity, editing)) return nullptr;
    const f32 position[] = {fraction, velocity};
    const jsize size = editing ? 4 : 2;
    auto out = env->NewFloatArray(size);
    if (out) env->SetFloatArrayRegion(out, 0, size, editing ? values : position);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeTemporalEase)(JNIEnv* env, jclass, jboolean toHandles, jfloat a, jfloat b, jfloat c, jfloat d,
                                                jfloat seconds, jfloat delta, jfloatArray out) {
    if (!out || env->GetArrayLength(out) < 4) return JNI_FALSE;
    f32 v[4]{};
    if (toHandles) {
        TemporalEase e;
        e.speedOut = a; e.influenceOut = b; e.speedIn = c; e.influenceIn = d;
        if (!temporal_ease_to_handles(e, seconds, delta, v)) return JNI_FALSE;
    } else {
        TemporalEase e;
        if (!temporal_ease_from_handles(a, b, c, d, seconds, delta, e)) return JNI_FALSE;
        v[0] = e.speedOut; v[1] = e.influenceOut; v[2] = e.speedIn; v[3] = e.influenceIn;
    }
    env->SetFloatArrayRegion(out, 0, 4, v);
    return JNI_TRUE;
}

/// O trecho de curva amostrado pelo MOTOR (`sample_keyframe_ease`) para o
/// gráfico do editor de curva: `out` recebe size valores em t = i/(size−1).
/// Devolve quantos escreveu (0 = pedido inválido).
AUREA_JNI jint AUREA_FN(nativeSampleEase)(JNIEnv* env, jclass, jint interp, jfloat x1, jfloat y1, jfloat x2, jfloat y2,
                                          jint power, jfloatArray out) {
    if (!out || interp < 0 || interp > static_cast<jint>(kLastInterpolation)) return 0;
    const jsize n = std::min<jsize>(env->GetArrayLength(out), 1025);
    if (n < 2) return 0;
    Keyframe k;
    k.interp = static_cast<Interpolation>(interp);
    k.bx1 = x1; k.by1 = y1; k.bx2 = x2; k.by2 = y2;
    k.easePower = clamp_ease_power(static_cast<u32>(std::max(power, 0)));
    f32 values[1025];
    const u32 count = sample_keyframe_ease(k, values, static_cast<u32>(n));
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(count), values);
    return env->ExceptionCheck() ? 0 : static_cast<jint>(count);
}

namespace {
/// Pontos livres vindos da UI ([x, y, inX, inY, outX, outY]…); falso = array inválido.
bool free_points_of(JNIEnv* env, jfloatArray points, std::vector<FreeEasePoint>& out) {
    if (!points) return false;
    const u32 count = static_cast<u32>(env->GetArrayLength(points)) / kFreeEaseFloats;
    if (count < 2 || count > kFreeEaseMaxPoints) return false;
    std::vector<f32> v(static_cast<usize>(count) * kFreeEaseFloats);
    env->GetFloatArrayRegion(points, 0, static_cast<jsize>(v.size()), v.data());
    if (env->ExceptionCheck()) return false;
    free_ease_from_floats(v.data(), count, out);
    free_ease_sanitize(out);
    return true;
}
jfloatArray free_points_array(JNIEnv* env, const std::vector<FreeEasePoint>& p) {
    std::vector<f32> v(p.size() * kFreeEaseFloats);
    const u32 n = free_ease_to_floats(p, v.data(), static_cast<u32>(p.size()));
    const jsize size = static_cast<jsize>(n * kFreeEaseFloats);
    jfloatArray out = env->NewFloatArray(size);
    if (out) env->SetFloatArrayRegion(out, 0, size, v.data());
    return out;
}
} // namespace

/// Uma curva do motor (interp + alças/parâmetros + força) em pontos livres
/// editáveis (`free_ease_from_curve`): o "partir de qualquer preset".
AUREA_JNI jfloatArray AUREA_FN(nativeFreeEaseFromCurve)(JNIEnv* env, jclass, jint interp, jfloat x1, jfloat y1, jfloat x2, jfloat y2, jint power) {
    if (interp < 0 || interp > static_cast<jint>(kLastInterpolation)) return nullptr;
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2)) return nullptr;
    std::vector<FreeEasePoint> p;
    free_ease_from_curve(static_cast<Interpolation>(interp), x1, y1, x2, y2, clamp_ease_power(static_cast<u32>(std::max(power, 0))), p);
    return free_points_array(env, p);
}

/// A curva livre amostrada pelo MOTOR (`free_ease_eval`) para o gráfico:
/// `out` recebe size valores em t = i/(size−1). Devolve quantos escreveu.
AUREA_JNI jint AUREA_FN(nativeSampleFreeEase)(JNIEnv* env, jclass, jfloatArray points, jfloatArray out) {
    std::vector<FreeEasePoint> p;
    if (!out || !free_points_of(env, points, p)) return 0;
    const jsize n = std::min<jsize>(env->GetArrayLength(out), 1025);
    if (n < 2) return 0;
    f32 values[1025];
    for (jsize i = 0; i < n; ++i) values[i] = free_ease_eval(p, static_cast<f32>(i) / static_cast<f32>(n - 1));
    env->SetFloatArrayRegion(out, 0, n, values);
    return env->ExceptionCheck() ? 0 : static_cast<jint>(n);
}

/// Põe um ponto em cima da curva no progresso `x` sem mudar a forma
/// (`free_ease_insert`); nulo = não coube.
AUREA_JNI jfloatArray AUREA_FN(nativeFreeEaseInsert)(JNIEnv* env, jclass, jfloatArray points, jfloat x) {
    std::vector<FreeEasePoint> p;
    if (!free_points_of(env, points, p) || !free_ease_insert(p, x)) return nullptr;
    return free_points_array(env, p);
}

/// Tira o ponto `index` (as pontas ficam, `free_ease_remove`); nulo = não pode.
AUREA_JNI jfloatArray AUREA_FN(nativeFreeEaseRemove)(JNIEnv* env, jclass, jfloatArray points, jint index) {
    std::vector<FreeEasePoint> p;
    if (index < 0 || !free_points_of(env, points, p) || !free_ease_remove(p, static_cast<u32>(index))) return nullptr;
    return free_points_array(env, p);
}

/// A curva com `cycles` ciclos (`free_ease_with_cycles`); nulo = pontos inválidos.
AUREA_JNI jfloatArray AUREA_FN(nativeFreeEaseWithCycles)(JNIEnv* env, jclass, jfloatArray points, jfloat cycles) {
    std::vector<FreeEasePoint> p;
    if (!free_points_of(env, points, p)) return nullptr;
    return free_points_array(env, free_ease_with_cycles(p, cycles));
}

AUREA_JNI jint AUREA_FN(nativeFreeEaseCycles)(JNIEnv* env, jclass, jfloatArray points) {
    std::vector<FreeEasePoint> p;
    return free_points_of(env, points, p) ? static_cast<jint>(free_ease_cycles(p)) : 0;
}

/// Lê um preset de curva: [interp, x1, y1, x2, y2, força]. Nulo = inválido.
AUREA_JNI jfloatArray AUREA_FN(nativeParseCurvePreset)(JNIEnv* env, jclass, jbyteArray json) {
    presets::Preset p;
    if (!presets::parse(utf8_of(env, json), p) || p.kind != presets::PresetKind::Curve) return nullptr;
    const f32 v[6] = {static_cast<f32>(p.curveInterp), p.x1, p.y1, p.x2, p.y2, static_cast<f32>(p.curvePower)};
    jfloatArray out = env->NewFloatArray(6);
    if (out) env->SetFloatArrayRegion(out, 0, 6, v);
    return out;
}

// =============================================================================
// Expressões. Texto atravessa em BYTES UTF-8 (não jstring): o JNI fala "UTF-8
// modificado", e um emoji no comentário da expressão (4 bytes) viraria abort
// no CheckJNI. Campos separados por \x1F; a fonte, quando vem, é o ÚLTIMO campo.
// =============================================================================
namespace {
std::string bytes_to_string(JNIEnv* env, jbyteArray a) {
    if (!a) return {};
    const jsize n = env->GetArrayLength(a);
    std::string s(static_cast<usize>(n), '\0');
    if (n) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(s.data()));
    return s;
}
jbyteArray string_to_bytes(JNIEnv* env, const std::string& s) {
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s.size()));
    if (out && !s.empty()) env->SetByteArrayRegion(out, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return out;
}
std::string diag_fields(const expr::Diagnostic& d) {
    return std::string(d.ok ? "1" : "0") + '\x1F' + std::to_string(d.line) + '\x1F' + std::to_string(d.column) + '\x1F' + d.message;
}
} // namespace

/// Trincas (property, effectIndex, paramIndex) de um IntArray; vazio se inválido.
static std::vector<u32> read_keys(JNIEnv* env, jintArray keys) {
    std::vector<u32> k;
    if (!keys) return k;
    const jsize n = env->GetArrayLength(keys);
    if (n <= 0 || n % 3 != 0 || n > 48) return k;
    k.resize(static_cast<usize>(n));
    env->GetIntArrayRegion(keys, 0, n, reinterpret_cast<jint*>(k.data()));
    return k;
}

/// Grava o MESMO texto nas trilhas `keys` (trincas), num passo de desfazer;
/// vazio remove. Devolve "ok US linha US coluna US mensagem" da sintaxe; nulo =
/// camada/propriedade inválida.
AUREA_JNI jbyteArray AUREA_FN(nativeSetExpression)(JNIEnv* env, jclass, jlong handle, jlong layer, jintArray keys, jbyteArray source) {
    NativeContext* c = ctx_of(handle);
    const std::vector<u32> k = read_keys(env, keys);
    if (!c || k.empty()) return nullptr;
    const std::string src = bytes_to_string(env, source);
    expr::Diagnostic d;
    const Status s = c->engine.set_expressions(static_cast<u64>(layer), k.data(), static_cast<u32>(k.size() / 3), src.c_str(), &d);
    if (!s.ok()) return nullptr;
    return string_to_bytes(env, diag_fields(d));
}

AUREA_JNI jboolean AUREA_FN(nativeSetExpressionEnabled)(JNIEnv* env, jclass, jlong handle, jlong layer, jintArray keys, jboolean enabled) {
    NativeContext* c = ctx_of(handle);
    const std::vector<u32> k = read_keys(env, keys);
    return c && !k.empty()
                   && c->engine.set_expressions_enabled(static_cast<u64>(layer), k.data(), static_cast<u32>(k.size() / 3), enabled == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

/// "existe US ligada US ok US linha US coluna US mensagem US valor US fonte"
/// (valor no playhead, unidade guardada). Nulo = camada não existe.
AUREA_JNI jbyteArray AUREA_FN(nativeQueryExpression)(JNIEnv* env, jclass, jlong handle, jlong layer, jint property,
                                                      jint effectIndex, jint paramIndex) {
    NativeContext* c = ctx_of(handle);
    if (!c || property < 0) return nullptr;
    Engine::ExpressionInfo info;
    if (!c->engine.query_expression(static_cast<u64>(layer), static_cast<u32>(property), static_cast<u32>(effectIndex),
                                    static_cast<u32>(paramIndex), info)) {
        return nullptr;
    }
    char value[32];
    std::snprintf(value, sizeof(value), "%.6g", static_cast<double>(info.value));
    // v70: o texto do texto-fonte vem antes da fonte (a fonte é sempre o último campo).
    std::string shown = info.text;
    for (char& ch : shown) if (ch == '\x1F') ch = ' ';
    const std::string out = std::string(info.exists ? "1" : "0") + '\x1F' + (info.enabled ? "1" : "0") + '\x1F'
                          + diag_fields(info.error) + '\x1F' + value + '\x1F' + shown + '\x1F' + info.source;
    return string_to_bytes(env, out);
}

/// Trilhas com expressão na camada: 4 ints por linha (property, effectIndex,
/// paramIndex, flags 1 ligada | 2 com erro).
AUREA_JNI jintArray AUREA_FN(nativeQueryExpressions)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<u32> rows(4 * (kMaxTrackCount + 1));
    const u32 n = c->engine.query_expressions(static_cast<u64>(layer), rows.data(), kMaxTrackCount + 1);
    jintArray out = env->NewIntArray(static_cast<jsize>(n * 4));
    if (out && n) env->SetIntArrayRegion(out, 0, static_cast<jsize>(n * 4), reinterpret_cast<const jint*>(rows.data()));
    return out;
}

/// Só a sintaxe (a folha valida enquanto a pessoa digita). Sem motor.
AUREA_JNI jbyteArray AUREA_FN(nativeCheckExpressionSyntax)(JNIEnv* env, jclass, jbyteArray source) {
    return string_to_bytes(env, diag_fields(expr::check_syntax(bytes_to_string(env, source))));
}

/// Fonte da camada de texto: "família\tpeso\titálico\tcaminho" (nulo = não é texto).
AUREA_JNI jstring AUREA_FN(nativeTextFont)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const std::string s = c->engine.text_font(static_cast<u64>(layer));
    return s.empty() ? nullptr : utf_string(env, s.c_str());
}

AUREA_JNI jboolean AUREA_FN(nativeSetVectorBlur)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat amount) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_vector_blur(static_cast<u64>(layer), amount) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeStartMotionTrack)(JNIEnv* env, jclass, jlong handle, jlong layer, jint tool, jint model, jboolean backward, jfloatArray points, jfloat feature, jfloat search, jfloat confidence, jboolean validateBack) {
    auto* c=ctx_of(handle);if(!c||!points)return JNI_FALSE;
    const auto n=env->GetArrayLength(points);if(n>8||n%2)return JNI_FALSE;
    f32 xy[8]{};if(n)env->GetFloatArrayRegion(points,0,n,xy);
    return c->engine.start_motion_track(layer,tool,model,backward,xy,n/2,feature,search,confidence,validateBack)?JNI_TRUE:JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeStartMotionRepair)(JNIEnv* env, jclass, jlong handle, jlong layer,
    jint tool, jlong first, jlong last, jfloatArray points) {
    auto* c = ctx_of(handle);
    if (!c || !points || env->GetArrayLength(points) != 8) return JNI_FALSE;
    f32 xy[8]{};
    env->GetFloatArrayRegion(points, 0, 8, xy);
    return !env->ExceptionCheck() && c->engine.start_motion_track(layer, tool, 0, false, xy, 4, 12, 48, .65f, false, first, last);
}
AUREA_JNI jboolean AUREA_FN(nativeFinishMotionRepair)(JNIEnv*, jclass, jlong handle, jboolean accept) {
    auto* c = ctx_of(handle);
    return c && c->engine.finish_motion_repair(accept);
}
AUREA_JNI void AUREA_FN(nativeCancelMotionTrack)(JNIEnv*,jclass,jlong handle){if(auto* c=ctx_of(handle))c->engine.cancel_motion_track();}
AUREA_JNI void AUREA_FN(nativePauseMotionTrack)(JNIEnv*, jclass, jlong handle, jboolean paused) {
    if (auto* c = ctx_of(handle)) (void)c->engine.pause_motion_track(paused);
}
AUREA_JNI jboolean AUREA_FN(nativeRestoreMotionTrack)(JNIEnv*,jclass,jlong handle,jlong layer){auto* c=ctx_of(handle);return c&&c->engine.restore_motion_track(layer)?JNI_TRUE:JNI_FALSE;}
AUREA_JNI jlong AUREA_FN(nativeMotionTrackSource)(JNIEnv*,jclass,jlong handle){auto* c=ctx_of(handle);return c?static_cast<jlong>(c->engine.motion_track_source()):0;}
AUREA_JNI jstring AUREA_FN(nativeMotionTrackStatus)(JNIEnv* env,jclass,jlong handle,jfloatArray out){
    auto* c=ctx_of(handle);if(!c||!out||env->GetArrayLength(out)<12)return nullptr;
    auto s=c->engine.motion_track_status();const f32 v[]={static_cast<f32>(s.state),s.progress,static_cast<f32>(s.frames),static_cast<f32>(s.validFrames),static_cast<f32>(s.tool),static_cast<f32>(s.lost),static_cast<f32>(s.reacquired),s.confidence,s.errorPx,s.cropPercent,static_cast<f32>(s.memoryBytes)/1048576.f,s.paused?1.f:0.f};
    env->SetFloatArrayRegion(out,0,12,v);return utf_string(env, s.message.c_str());
}
AUREA_JNI jfloatArray AUREA_FN(nativeMotionTrackReview)(JNIEnv* env, jclass, jlong handle, jlong source) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto values = c->engine.motion_track_review(source, 160);
    auto out = env->NewFloatArray(static_cast<jsize>(values.size()));
    if (out && !values.empty()) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(values.size()), values.data());
    return out;
}
AUREA_JNI jfloatArray AUREA_FN(nativeMotionTrackTrail)(JNIEnv* env, jclass, jlong handle, jlong source, jlong frame) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto values = c->engine.motion_track_trail(source, frame);
    auto out = env->NewFloatArray(static_cast<jsize>(values.size()));
    if (out && !values.empty()) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(values.size()), values.data());
    return out;
}
AUREA_JNI jstring AUREA_FN(nativeMotionTrackCsv)(JNIEnv* env, jclass, jlong handle, jlong source) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto csv = c->engine.motion_track_csv(source);
    return csv.empty() ? nullptr : utf_string(env, csv.c_str());
}
AUREA_JNI jint AUREA_FN(nativeApplyLandmarkTracks)(JNIEnv* env, jclass, jlong handle, jlong source, jfloatArray rows, jboolean face) {
    auto* c = ctx_of(handle);
    if (!c || !rows) return 0;
    constexpr jsize stride = 2 + 33 * 4;
    const jsize length = env->GetArrayLength(rows);
    if (length % stride || length > 9000 * stride) return 0;
    std::vector<f32> samples(static_cast<usize>(length));
    if (length) env->GetFloatArrayRegion(rows, 0, length, samples.data());
    if (env->ExceptionCheck()) return 0;
    return static_cast<jint>(c->engine.apply_landmark_tracks(source, samples.data(), static_cast<u32>(length / stride), face));
}
AUREA_JNI jint AUREA_FN(nativeMotionTrackFeatures)(JNIEnv* env, jclass, jlong handle, jlong frame, jfloatArray out) {
    auto* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 12) return 0;
    f32 features[12]{};
    const u32 count = c->engine.motion_track_features(frame, features, 4);
    if (count) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(count * 3), features);
    return static_cast<jint>(count);
}
AUREA_JNI jlong AUREA_FN(nativeApplyMotionTrack)(JNIEnv*,jclass,jlong handle,jlong target,jint apply,jboolean lock,jfloat smooth,jfloat maxScale,jint crop){
    auto* c=ctx_of(handle);if(!c)return -1;auto r=c->engine.apply_motion_track(target,apply,lock,smooth,maxScale,crop);return r.ok()?static_cast<jlong>(*r):-static_cast<jlong>(r.code());
}
AUREA_JNI jboolean AUREA_FN(nativeStartCameraTrack)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.start_camera_track(static_cast<u64>(layer), static_cast<u32>(mode)) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jfloatArray AUREA_FN(nativeCameraTrackReconstruction)(JNIEnv* env, jclass, jlong handle, jlong source, jlong frame) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto values = c->engine.camera_track_reconstruction(source, frame);
    auto out = env->NewFloatArray(static_cast<jsize>(values.size()));
    if (out && !values.empty()) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(values.size()), values.data());
    return out;
}

/// Com tipo de tomada (0 FOV fixa, 1 zoom variável, 2 FOV informada), método
/// (0 auto, 1 típico, 2 tripé, 3 cena quase plana) e lente (1 = estimar k1/k2).
AUREA_JNI jboolean AUREA_FN(nativeStartCameraTrackEx)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode, jint motion,
                                                      jfloat knownFov, jint shotType, jint lens) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.start_camera_track(static_cast<u64>(layer), static_cast<u32>(std::max(0, mode)), static_cast<u32>(std::max(0, motion)),
                                             knownFov, static_cast<u32>(std::max(0, shotType)), static_cast<u32>(std::max(0, lens))) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeCancelCameraTrack)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.cancel_camera_track();
}

/// {estado, progresso, quadros, resolvidos, rastros, pontos, erro px, confiança,
///  FOV°, só rotação, do cache}; com 22 lugares, também {tipo de tomada,
///  método, FOV inicial°, FOV final°, FOV mín°, FOV máx°, k1, k2, lente
///  resolvida, k2 resolvido, erro médio em px da fonte}; devolve a mensagem.
AUREA_JNI jstring AUREA_FN(nativeCameraTrackStatus)(JNIEnv* env, jclass, jlong handle, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 11) return nullptr;
    const Engine::CameraTrackStatus s = c->engine.camera_track_status();
    const f32 v[22] = {static_cast<f32>(s.state), s.progress, static_cast<f32>(s.frames), static_cast<f32>(s.framesSolved),
                       static_cast<f32>(s.tracks), static_cast<f32>(s.inliers), s.rmsError, s.confidence, s.fovDeg,
                       s.rotationOnly ? 1.0f : 0.0f, s.cached ? 1.0f : 0.0f,
                       static_cast<f32>(s.shotType), static_cast<f32>(s.method), s.fovStartDeg, s.fovEndDeg, s.fovMinDeg, s.fovMaxDeg,
                       s.k1, s.k2, s.lensSolved ? 1.0f : 0.0f, s.k2Solved ? 1.0f : 0.0f, s.averageErrorPx};
    env->SetFloatArrayRegion(out, 0, env->GetArrayLength(out) >= 22 ? 22 : 11, v);
    return utf_string(env, s.message.c_str());
}

/// Por quadro analisado: (FOV°, erro médio em px da fonte, −1 = sem pose); devolve quantos.
AUREA_JNI jint AUREA_FN(nativeCameraTrackFrameInfo)(JNIEnv* env, jclass, jlong handle, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const u32 cap = std::min<u32>(tracking::kMaxCameraTrackFrames, static_cast<u32>(env->GetArrayLength(out) / 2));
    std::vector<f32> v(static_cast<usize>(cap) * 2);
    const u32 n = c->engine.camera_track_frame_info(v.data(), cap);
    if (n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n * 2), v.data());
    return static_cast<jint>(n);
}

/// "Distorção da lente" com o k1/k2 do solve na camada: redistort = false remove
/// (no vídeo), true aplica (na CG). Devolve o id do efeito ou −código.
AUREA_JNI jlong AUREA_FN(nativeAddCameraTrackLensEffect)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean redistort) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u32> r = c->engine.add_camera_track_lens_effect(static_cast<u64>(layer), redistort == JNI_TRUE);
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

/// Pontos seguidos no quadro (x, y, estado) em px da composição; devolve quantos.
AUREA_JNI jint AUREA_FN(nativeCameraTrackFeatures)(JNIEnv* env, jclass, jlong handle, jlong frame, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const jsize cap = env->GetArrayLength(out) / 3;
    std::vector<f32> v(static_cast<usize>(cap) * 3);
    const u32 n = c->engine.camera_track_features(frame, v.data(), static_cast<u32>(cap));
    if (n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n * 3), v.data());
    return static_cast<jint>(n);
}

AUREA_JNI jlong AUREA_FN(nativeApplyCameraTrack)(JNIEnv*, jclass, jlong handle, jlong frame, jfloat x0, jfloat y0, jfloat x1, jfloat y1) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.apply_camera_track(frame, Vec4{x0, y0, x1, y1});
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}
AUREA_JNI jboolean AUREA_FN(nativeRefineCameraTrack)(JNIEnv*,jclass,jlong handle,jboolean remove,jint motion,jfloat fov) {
    auto* c=ctx_of(handle);return c&&c->engine.refine_camera_track(remove,motion,fov)?JNI_TRUE:JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRefineCameraTrackEx)(JNIEnv*,jclass,jlong handle,jboolean remove,jint motion,jfloat fov,jint shotType,jint lens) {
    auto* c=ctx_of(handle);
    return c&&c->engine.refine_camera_track(remove,static_cast<u32>(std::max(0,motion)),fov,static_cast<u32>(std::max(0,shotType)),static_cast<u32>(std::max(0,lens)))?JNI_TRUE:JNI_FALSE;
}
AUREA_JNI jint AUREA_FN(nativeCameraTrackTarget)(JNIEnv* env,jclass,jlong handle,jlong frame,jfloatArray out){
    auto* c=ctx_of(handle);if(!c||!out||env->GetArrayLength(out)<64)return 0;f32 data[64]{};const auto n=c->engine.camera_track_target(frame,data,32);if(n)env->SetFloatArrayRegion(out,0,n*2,data);return static_cast<jint>(n);
}
AUREA_JNI jboolean AUREA_FN(nativeCalibrateCameraScene)(JNIEnv*,jclass,jlong handle,jint operation,jfloat distance){auto* c=ctx_of(handle);return c&&c->engine.calibrate_camera_scene(operation,distance)?JNI_TRUE:JNI_FALSE;}
AUREA_JNI jboolean AUREA_FN(nativePlaceModelOnTrack)(JNIEnv*,jclass,jlong handle,jlong layer){auto* c=ctx_of(handle);return c&&c->engine.place_model_on_track(layer)?JNI_TRUE:JNI_FALSE;}

AUREA_JNI jboolean AUREA_FN(nativeRestoreCameraTrack)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.restore_camera_track(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jint AUREA_FN(nativeCameraTrackDetails)(JNIEnv* env, jclass, jlong handle, jlong frame, jfloatArray out) {
    NativeContext* c = ctx_of(handle); if (!c || !out) return 0;
    const u32 cap = std::min<u32>(1500, static_cast<u32>(env->GetArrayLength(out) / 6));
    std::vector<f32> data(cap * 6);
    const u32 count = c->engine.camera_track_features_detail(frame, data.data(), cap);
    if (count) env->SetFloatArrayRegion(out, 0, count * 6, data.data());
    return static_cast<jint>(count);
}
AUREA_JNI jint AUREA_FN(nativeSelectCameraTrackPoints)(JNIEnv* env, jclass, jlong handle, jintArray ids, jint operation) {
    NativeContext* c = ctx_of(handle); if (!c || !ids || env->GetArrayLength(ids) > 1500) return 0;
    std::vector<jint> input(static_cast<usize>(env->GetArrayLength(ids)));
    if (!input.empty()) env->GetIntArrayRegion(ids, 0, static_cast<jsize>(input.size()), input.data());
    std::vector<u32> values; for (jint value : input) if (value >= 0) values.push_back(static_cast<u32>(value));
    return static_cast<jint>(c->engine.select_camera_track_points(values.data(), static_cast<u32>(values.size()), static_cast<u32>(operation)));
}
AUREA_JNI jint AUREA_FN(nativeSelectCameraTrackPolygon)(JNIEnv* env, jclass, jlong handle, jlong frame,
                                                       jfloatArray xy, jint operation, jboolean onlyGood) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const jsize size = xy ? env->GetArrayLength(xy) : 0;
    std::array<f32, tracking::kMaxCameraTrackLassoVertices * 2> vertices;
    if (size % 2 || static_cast<usize>(size) > vertices.size())
        return static_cast<jint>(c->engine.select_camera_track_points(nullptr, 0, 1));
    if (size) env->GetFloatArrayRegion(xy, 0, size, vertices.data());
    return static_cast<jint>(c->engine.select_camera_track_polygon(frame, vertices.data(),
        static_cast<u32>(size / 2), static_cast<u32>(operation), onlyGood == JNI_TRUE));
}
AUREA_JNI jlong AUREA_FN(nativeCreateCameraTrackObject)(JNIEnv*, jclass, jlong handle, jint kind) {
    NativeContext* c = ctx_of(handle); if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto result = c->engine.apply_camera_track(-1, {}, static_cast<u32>(kind));
    return result.ok() ? static_cast<jlong>(*result) : -static_cast<jlong>(result.code());
}

AUREA_JNI jdouble AUREA_FN(nativeQueryTimeRemapCurrentSource)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.query_time_remap_current_source(static_cast<u64>(layer)) : std::nan("");
}

AUREA_JNI jint AUREA_FN(nativeQueryTimeRemap)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const jsize n = env->GetArrayLength(out);
    std::vector<f32> v(static_cast<usize>(n));
    const u32 w = c->engine.query_time_remap(static_cast<u64>(layer), v.data(), static_cast<u32>(n));
    if (w) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(w), v.data());
    return static_cast<jint>(w);
}

AUREA_JNI jboolean AUREA_FN(nativeSetTimeRemapValue)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame, jfloat value) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_time_remap_value(static_cast<u64>(layer), frame, value) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeEditTimeRemapKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jlong frame,
                                               jfloat value, jint interp) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.edit_time_remap_key(static_cast<u64>(layer), index, frame, value, interp) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveTimeRemapKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.remove_time_remap_key(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryModelBones)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const u32 need = c->engine.query_model_bones(static_cast<u64>(layer), nullptr, 0);
    if (!out || need == 0) return static_cast<jint>(need);
    const jsize n = env->GetArrayLength(out);
    if (static_cast<u32>(n) < need) return static_cast<jint>(need);
    std::vector<f32> v(need);
    const u32 w = c->engine.query_model_bones(static_cast<u64>(layer), v.data(), need);
    if (w && w <= need) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(w), v.data());
    return static_cast<jint>(w);
}

AUREA_JNI jboolean AUREA_FN(nativeDragBone)(JNIEnv*, jclass, jlong handle, jlong layer, jint node, jfloat dx, jfloat dy,
                                           jfloat twist, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && node >= 0 && c->engine.drag_bone(static_cast<u64>(layer), static_cast<u32>(node), dx, dy, twist, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeToggleBoneKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint node) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.toggle_bone_key(static_cast<u64>(layer), node) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeResetBonePose)(JNIEnv*, jclass, jlong handle, jlong layer, jint node) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.reset_bone_pose(static_cast<u64>(layer), node) ? JNI_TRUE : JNI_FALSE;
}

// --- Esqueleto 3D (0.4.5) — EngineRigSkeleton.cpp. Par do iOS: AureaEngine.mm. ---
/// Anéis do osso (Engine::kBoneGizmoFloats); array curto devolve o tamanho pedido.
AUREA_JNI jint AUREA_FN(nativeQueryBoneGizmo)(JNIEnv* env, jclass, jlong handle, jlong layer, jint node, jfloat radius,
                                             jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    f32 v[Engine::kBoneGizmoFloats];
    const u32 w = c->engine.query_bone_gizmo(static_cast<u64>(layer), node, radius, v, Engine::kBoneGizmoFloats);
    if (!out || w == 0) return static_cast<jint>(w);
    if (env->GetArrayLength(out) < static_cast<jsize>(w)) return static_cast<jint>(w);
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(w), v);
    return static_cast<jint>(w);
}

AUREA_JNI jboolean AUREA_FN(nativeDragBoneRing)(JNIEnv*, jclass, jlong handle, jlong layer, jint node, jint axis, jfloat x0,
                                               jfloat y0, jfloat x1, jfloat y1, jfloat radius, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && node >= 0 && axis >= 0
        && c->engine.drag_bone_ring(static_cast<u64>(layer), static_cast<u32>(node), static_cast<u32>(axis), x0, y0, x1, y1,
                                    radius, continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

/// 4 floats por osso {nó, X, Y, Z °}.
AUREA_JNI jboolean AUREA_FN(nativeSetBoneRotations)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray values,
                                                   jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || !values) return JNI_FALSE;
    const jsize n = env->GetArrayLength(values);
    if (n < 4) return JNI_FALSE;
    std::vector<f32> v(static_cast<usize>(n));
    env->GetFloatArrayRegion(values, 0, n, v.data());
    return c->engine.set_bone_rotations(static_cast<u64>(layer), v.data(), static_cast<u32>(n / 4), continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeBoneMirrorPartner)(JNIEnv*, jclass, jlong handle, jlong layer, jint node) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.bone_mirror_partner(static_cast<u64>(layer), node) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeMirrorBonePose)(JNIEnv*, jclass, jlong handle, jlong layer, jint node) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.mirror_bone_pose(static_cast<u64>(layer), node) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeDragBoneIk)(JNIEnv*, jclass, jlong handle, jlong layer, jint node, jfloat dx, jfloat dy,
                                             jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && node >= 0
        && c->engine.drag_bone_ik(static_cast<u64>(layer), static_cast<u32>(node), dx, dy, continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

// ---- AutoRig 3D (0.3.6 BETA) — Engine::humanoid_* / autorig_* -------------------------
namespace {
template <class Q>
jint fill_floats(JNIEnv* env, jfloatArray out, Q query) {
    const u32 need = query(nullptr, 0u);
    if (!out || need == 0) return static_cast<jint>(need);
    if (static_cast<u32>(env->GetArrayLength(out)) < need) return static_cast<jint>(need);
    std::vector<f32> v(need);
    const u32 w = query(v.data(), need);
    if (w && w <= need) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(w), v.data());
    return static_cast<jint>(w);
}
} // namespace

AUREA_JNI jint AUREA_FN(nativeHumanoidStatus)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.humanoid_status(static_cast<u64>(layer)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeAutoRigStart)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.autorig_start(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

/// [0] estado, [1] progresso, [2] erro (rig::AutoRigError).
AUREA_JNI void AUREA_FN(nativeAutoRigProgress)(JNIEnv* env, jclass, jlong handle, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 3) return;
    const Engine::AutoRigProgress p = c->engine.autorig_progress();
    const f32 v[3]{static_cast<f32>(p.state), p.progress, static_cast<f32>(p.error)};
    env->SetFloatArrayRegion(out, 0, 3, v);
}

AUREA_JNI void AUREA_FN(nativeAutoRigCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.autorig_cancel();
}

AUREA_JNI jint AUREA_FN(nativeQueryHumanoidJoints)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    return fill_floats(env, out, [&](f32* o, u32 cap) { return c->engine.query_humanoid_joints(static_cast<u64>(layer), o, cap); });
}

AUREA_JNI jboolean AUREA_FN(nativeHumanoidMoveJoint)(JNIEnv*, jclass, jlong handle, jlong layer, jint bone, jfloat x, jfloat y) {
    NativeContext* c = ctx_of(handle);
    return c && bone >= 0 && c->engine.humanoid_move_joint(static_cast<u64>(layer), static_cast<u32>(bone), x, y) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeHumanoidAssignBone)(JNIEnv*, jclass, jlong handle, jlong layer, jint bone, jint node) {
    NativeContext* c = ctx_of(handle);
    return c && bone >= 0 && c->engine.humanoid_assign_bone(static_cast<u64>(layer), static_cast<u32>(bone), node) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jstring AUREA_FN(nativeModelNodeName)(JNIEnv* env, jclass, jlong handle, jlong layer, jint node) {
    NativeContext* c = ctx_of(handle);
    const std::string s = c ? c->engine.model_node_name(static_cast<u64>(layer), node) : std::string{};
    return utf_string(env, s.c_str());
}

// 0.5.2 "Prender a um osso".
AUREA_JNI jintArray AUREA_FN(nativeModelAttachBones)(JNIEnv* env, jclass, jlong handle, jlong model) {
    NativeContext* c = ctx_of(handle);
    const std::vector<i32> bones = c ? c->engine.model_attach_bones(static_cast<u64>(model)) : std::vector<i32>{};
    jintArray out = env->NewIntArray(static_cast<jsize>(bones.size()));
    if (out && !bones.empty()) env->SetIntArrayRegion(out, 0, static_cast<jsize>(bones.size()), reinterpret_cast<const jint*>(bones.data()));
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerParentBone)(JNIEnv*, jclass, jlong handle, jlong layer, jlong model, jint node) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_parent_bone(static_cast<u64>(layer), static_cast<u64>(model), node).ok() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeLayerParentBone)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.layer_parent_bone(static_cast<u64>(layer)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeDragBoneTranslate)(JNIEnv*, jclass, jlong handle, jlong layer, jint node, jfloat dx, jfloat dy,
                                                    jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && node >= 0 && c->engine.drag_bone_translate(static_cast<u64>(layer), static_cast<u32>(node), dx, dy, continuing == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeHumanoidSetIk)(JNIEnv*, jclass, jlong handle, jlong layer, jint limb, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && limb >= 0 && c->engine.humanoid_set_ik(static_cast<u64>(layer), static_cast<u32>(limb), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryHumanoidIk)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    return fill_floats(env, out, [&](f32* o, u32 cap) { return c->engine.query_humanoid_ik(static_cast<u64>(layer), o, cap); });
}

AUREA_JNI jboolean AUREA_FN(nativeDragHumanoidIk)(JNIEnv*, jclass, jlong handle, jlong layer, jint limb, jboolean pole, jfloat dx,
                                                 jfloat dy, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && limb >= 0 && c->engine.drag_humanoid_ik(static_cast<u64>(layer), static_cast<u32>(limb), pole == JNI_TRUE, dx, dy,
                                                        continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeToggleHumanoidIkKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint limb) {
    NativeContext* c = ctx_of(handle);
    return c && limb >= 0 ? c->engine.toggle_humanoid_ik_key(static_cast<u64>(layer), static_cast<u32>(limb)) : -1;
}

// ---- Motion Capture (0.3.6 BETA) — Engine::mocap_* ----------------------------------
AUREA_JNI jint AUREA_FN(nativeMocapBegin)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.mocap_begin(static_cast<u64>(layer)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeMocapPushFrames)(JNIEnv* env, jclass, jlong handle, jfloatArray data, jint frames, jfloat aspect) {
    NativeContext* c = ctx_of(handle);
    if (!c || !data || frames <= 0) return JNI_FALSE;
    const jsize n = env->GetArrayLength(data);
    const u32 count = std::min<u32>(static_cast<u32>(frames), static_cast<u32>(n) / rig::kMocapFrameFloats);
    if (count == 0) return JNI_FALSE;
    std::vector<f32> v(static_cast<usize>(count) * rig::kMocapFrameFloats);
    env->GetFloatArrayRegion(data, 0, static_cast<jsize>(v.size()), v.data());
    return c->engine.mocap_push_frames(v.data(), count, aspect) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMocapAnalyze)(JNIEnv* env, jclass, jlong handle, jfloatArray params) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    f32 p[Engine::kMocapParams]{1.0f, 0.5f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    u32 n = 0;
    if (params) {
        n = std::min<u32>(Engine::kMocapParams, static_cast<u32>(env->GetArrayLength(params)));
        env->GetFloatArrayRegion(params, 0, static_cast<jsize>(n), p);
    }
    return c->engine.mocap_analyze(p, Engine::kMocapParams) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeMocapCancel)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.mocap_cancel();
}

AUREA_JNI jfloat AUREA_FN(nativeMocapProgress)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.mocap_progress() : 0.0f;
}

AUREA_JNI jint AUREA_FN(nativeMocapReport)(JNIEnv* env, jclass, jlong handle, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || static_cast<u32>(env->GetArrayLength(out)) < Engine::kMocapReportFloats)
        return static_cast<jint>(Engine::kMocapReportFloats);
    f32 v[Engine::kMocapReportFloats]{};
    const u32 w = c->engine.mocap_report(v, Engine::kMocapReportFloats);
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(Engine::kMocapReportFloats), v);
    return static_cast<jint>(w);
}

AUREA_JNI jboolean AUREA_FN(nativeMocapPreview)(JNIEnv*, jclass, jlong handle, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.mocap_preview(on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeMocapApply)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.mocap_apply() : -1;
}

AUREA_JNI void AUREA_FN(nativeMocapEnd)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.mocap_end();
}

AUREA_JNI jint AUREA_FN(nativeModelCameraCount)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.model_camera_count(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jint AUREA_FN(nativeAddModelCameras)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.add_model_cameras(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jint AUREA_FN(nativeQuerySpeedCurve)(JNIEnv* env, jclass, jlong handle, jlong layer, jint samples, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || samples < 0) return 0;
    const jsize n = env->GetArrayLength(out);
    std::vector<f32> v(static_cast<usize>(n));
    const u32 w = c->engine.query_speed_curve(static_cast<u64>(layer), static_cast<u32>(samples), v.data(), static_cast<u32>(n));
    if (w) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(w), v.data());
    return static_cast<jint>(w);
}

AUREA_JNI jboolean AUREA_FN(nativeApplySpeedCurve)(JNIEnv*, jclass, jlong handle, jlong layer, jint preset) {
    NativeContext* c = ctx_of(handle);
    return c && preset >= 0 && c->engine.apply_speed_curve(static_cast<u64>(layer), static_cast<u32>(preset)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeEditSpeedKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint index, jlong frame, jfloat speed, jint interp) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.edit_speed_key(static_cast<u64>(layer), index, frame, speed, interp) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveSpeedKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && index >= 0 && c->engine.remove_speed_key(static_cast<u64>(layer), static_cast<u32>(index)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeReverseTimeRemap)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.reverse_time_remap(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetKeepPitch)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_keep_pitch(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetFrameBlend)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_frame_blend(static_cast<u64>(layer), static_cast<u32>(mode)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeSetCompositionMotionBlur)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_composition_motion_blur(on == JNI_TRUE);
}

AUREA_JNI void AUREA_FN(nativeSetShutterAngle)(JNIEnv*, jclass, jlong handle, jfloat degrees) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_shutter_angle(degrees);
}

AUREA_JNI jfloat AUREA_FN(nativeMotionBlurState)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    bool on = false;
    f32 shutter = 180.0f;
    if (!c || !c->engine.query_motion_blur(on, shutter)) return 0.0f;
    return on ? shutter + 1.0f : -(shutter + 1.0f);   // sinal = ligado; módulo − 1 = obturador
}

AUREA_JNI jboolean AUREA_FN(nativeQueryMotionBlurSettings)(JNIEnv* env, jclass, jlong handle, jfloatArray output) {
    NativeContext* c = ctx_of(handle);
    MotionBlurSettings settings;
    if (!c || !output || env->GetArrayLength(output) < 6 ||
        !c->engine.query_motion_blur_settings(settings)) return JNI_FALSE;
    // 0.3.2: [6] = motion blur 3D rápido (vetores) — só quando o array tem 7.
    const jfloat values[] = {settings.enabled ? 1.0f : 0.0f, settings.shutterAngle,
        settings.shutterPhase, static_cast<jfloat>(settings.samples),
        static_cast<jfloat>(settings.adaptiveLimit), static_cast<jfloat>(settings.previewSamples),
        settings.vectorBlur ? 1.0f : 0.0f};
    env->SetFloatArrayRegion(output, 0, env->GetArrayLength(output) >= 7 ? 7 : 6, values);
    return env->ExceptionCheck() ? JNI_FALSE : JNI_TRUE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMotionBlurVector)(JNIEnv*, jclass, jlong handle, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_motion_blur_vector(on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetMotionBlurSettings)(JNIEnv*, jclass, jlong handle,
    jboolean enabled, jfloat angle, jfloat phase, jint samples, jint adaptiveLimit) {
    NativeContext* c = ctx_of(handle);
    if (!c || samples < 0 || adaptiveLimit < 0) return JNI_FALSE;
    return c->engine.set_motion_blur_settings(enabled == JNI_TRUE, angle, phase,
        static_cast<u32>(samples), static_cast<u32>(adaptiveLimit)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeSetEditMode)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_edit_mode(on == JNI_TRUE);
}

AUREA_JNI jboolean AUREA_FN(nativeEditMode)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.edit_mode() ? JNI_TRUE : JNI_FALSE;
}

// Interface do projeto (0.2.5): 0 = Composição, 3 = AUREACUT, 2 = Edição.
AUREA_JNI jboolean AUREA_FN(nativeSetProjectUiMode)(JNIEnv*, jclass, jlong handle, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && mode >= 0 && c->engine.set_project_ui_mode(static_cast<u32>(mode)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeProjectUiMode)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.project_ui_mode()) : 0;
}

// AUREACUT (kUiModeCut): as regras moram em EngineCut.cpp.
AUREA_JNI void AUREA_FN(nativeSetCutFollow)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_cut_follow(on == JNI_TRUE);
}

AUREA_JNI jboolean AUREA_FN(nativeCutPrepare)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.cut_prepare() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCutInsertMain)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jlong frame) {
    NativeContext* c = ctx_of(handle);
    if (!c || !ids) return JNI_FALSE;
    const jsize n = env->GetArrayLength(ids);
    std::vector<u64> v(static_cast<usize>(n));
    env->GetLongArrayRegion(ids, 0, n, reinterpret_cast<jlong*>(v.data()));
    return c->engine.cut_insert_main(v.data(), static_cast<u32>(n), static_cast<i64>(frame)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCutToOverlay)(JNIEnv*, jclass, jlong handle, jlong layer, jlong atFrame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.cut_to_overlay(static_cast<u64>(layer), static_cast<i64>(atFrame)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeCutPlace)(JNIEnv*, jclass, jlong handle, jlong layer, jlong start, jlong length,
                                            jlong laneOf, jboolean restack) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.cut_place(static_cast<u64>(layer), static_cast<i64>(start), static_cast<i64>(length),
                                    static_cast<u64>(laneOf), restack == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeCutDuplicate)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.cut_duplicate(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jlong AUREA_FN(nativeCutBackdrop)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.cut_backdrop(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveClipToOverlay)(JNIEnv*, jclass, jlong handle, jlong layer, jlong atFrame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.move_clip_to_overlay(static_cast<u64>(layer), static_cast<i64>(atFrame)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetCutTransition)(JNIEnv* env, jclass, jlong handle, jlong outgoing, jlong incoming,
                                                  jint type, jint frames, jstring layerName) {
    NativeContext* c = ctx_of(handle);
    if (!c || type < 0 || frames < 0) return JNI_FALSE;
    const auto name = to_string(env, layerName);
    return c->engine.set_cut_transition(static_cast<u64>(outgoing), static_cast<u64>(incoming),
        static_cast<u32>(type), static_cast<u32>(frames), name.empty() ? nullptr : name.c_str()) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeCutTransition)(JNIEnv*, jclass, jlong handle, jlong incoming) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.cut_transition(static_cast<u64>(incoming))) : 0;
}

AUREA_JNI jlong AUREA_FN(nativeCutTransitionLayer)(JNIEnv*, jclass, jlong handle, jlong incoming) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.cut_transition_layer(static_cast<u64>(incoming))) : 0;
}

AUREA_JNI jlongArray AUREA_FN(nativeCutTransitionLayerInfo)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    u64 outgoing = 0, incoming = 0;
    u32 preset = 0, frames = 0;
    if (!c || !c->engine.cut_transition_layer_info(static_cast<u64>(layer), outgoing, incoming, preset, frames))
        return nullptr;
    const jlong values[] = {static_cast<jlong>(outgoing), static_cast<jlong>(incoming),
                            static_cast<jlong>(preset), static_cast<jlong>(frames)};
    jlongArray result = env->NewLongArray(4);
    if (result) env->SetLongArrayRegion(result, 0, 4, values);
    return result;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveClipToMainTrack)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.move_clip_to_main_track(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeRippleDelete)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    if (!c || !ids) return JNI_FALSE;
    const jsize n = env->GetArrayLength(ids);
    std::vector<u64> v(static_cast<usize>(n));
    env->GetLongArrayRegion(ids, 0, n, reinterpret_cast<jlong*>(v.data()));
    return c->engine.ripple_delete(v.data(), static_cast<u32>(n)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeArrangeTracks)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.arrange_tracks() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeDropClips)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jlong delta, jlong anchor,
                                          jboolean insert, jboolean copy) {
    NativeContext* c = ctx_of(handle);
    if (!c || !ids) return 0;
    const jsize n = env->GetArrayLength(ids);
    std::vector<u64> v(static_cast<usize>(n));
    env->GetLongArrayRegion(ids, 0, n, reinterpret_cast<jlong*>(v.data()));
    return static_cast<jlong>(c->engine.drop_clips(v.data(), static_cast<u32>(n), delta, static_cast<u64>(anchor),
                                                   insert == JNI_TRUE, copy == JNI_TRUE));
}

AUREA_JNI jlong AUREA_FN(nativeRemoveGaps)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.remove_gaps()) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeEditClipTime)(JNIEnv*, jclass, jlong handle, jlong layer, jint operation,
                                               jlong amount, jlong previous, jlong next) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.edit_clip_time(layer, static_cast<u32>(operation), amount, previous, next) ? JNI_TRUE : JNI_FALSE;
}

// Omega timeline (área 03, P1-8): alça de velocidade.
AUREA_JNI jboolean AUREA_FN(nativeStretchLayerSpan)(JNIEnv*, jclass, jlong handle, jlong layer, jlong start, jlong end) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.stretch_layer_span(static_cast<u64>(layer), start, end) ? JNI_TRUE : JNI_FALSE;
}

// Omega painel: (área 04) painel da camada — EngineOmegaLayer.cpp.
AUREA_JNI jint AUREA_FN(nativeQueryLayerPanel)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.query_layer_panel(static_cast<u64>(layer), frame)) : 0;
}
AUREA_JNI jboolean AUREA_FN(nativeMoveLayerToPlayhead)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame, jboolean alignEnd) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.move_layer_to_playhead(static_cast<u64>(layer), frame, alignEnd == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRetimeLayerToPlayhead)(JNIEnv*, jclass, jlong handle, jlong layer, jint edge, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && edge >= 0 && c->engine.retime_layer_to_playhead(static_cast<u64>(layer), static_cast<u32>(edge), frame) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeSetLayerSpeedBaked)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat speed) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_speed_baked(static_cast<u64>(layer), speed) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryClipTimeActions)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.query_clip_time_actions(layer, frame)) : 0;
}

AUREA_JNI jboolean AUREA_FN(nativeSetLayerMagneticTrack)(JNIEnv*, jclass, jlong handle, jlong layer, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_layer_magnetic_track(static_cast<u64>(layer), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeLayerMagneticTrack)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.layer_magnetic_track(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeReorderClip)(JNIEnv*, jclass, jlong handle, jlong layer, jlong targetFrame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.reorder_clip(static_cast<u64>(layer), targetFrame) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveLayerToRow)(JNIEnv*, jclass, jlong handle, jlong layer, jlong anchor, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.move_layer_to_row(static_cast<u64>(layer), static_cast<u64>(anchor), mode) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeTrimComposition)(JNIEnv*, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.trim_composition(frame) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeMarkBeatLive)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.mark_beat_live()) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleMarker)(JNIEnv*, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.toggle_marker(frame) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveMarker)(JNIEnv*, jclass, jlong handle, jlong from, jlong to) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.move_marker(from, to) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeQueryMarkers)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const jsize len = env->GetArrayLength(out);
    std::vector<i64> tmp(static_cast<usize>(len));
    const u32 total = c->engine.query_markers(tmp.data(), static_cast<u32>(len / 3));
    const jsize copy = std::min<jsize>(len, static_cast<jsize>(std::min<u32>(total, static_cast<u32>(len / 3)) * 3));
    if (copy > 0) env->SetLongArrayRegion(out, 0, copy, reinterpret_cast<const jlong*>(tmp.data()));
    return static_cast<jint>(total);
}

AUREA_JNI jboolean AUREA_FN(nativeEditMarker)(JNIEnv* env, jclass, jlong handle, jlong from, jlong to, jint color, jbyteArray label) {
    NativeContext* c = ctx_of(handle);
    if (!c || !label) return JNI_FALSE;
    const jsize size = env->GetArrayLength(label);
    if (size > 1024) return JNI_FALSE;
    std::string text(static_cast<usize>(size), '\0');
    if (size) env->GetByteArrayRegion(label, 0, size, reinterpret_cast<jbyte*>(text.data()));
    return c->engine.edit_marker(from, to, static_cast<u32>(color), text) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeDeleteMarker)(JNIEnv*, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.delete_marker(frame) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jbyteArray AUREA_FN(nativeMarkerLabel)(JNIEnv* env, jclass, jlong handle, jlong frame) {
    NativeContext* c = ctx_of(handle);
    const std::string text = c ? c->engine.marker_label(frame) : std::string{};
    jbyteArray result = env->NewByteArray(static_cast<jsize>(text.size()));
    if (result && !text.empty()) env->SetByteArrayRegion(result, 0, static_cast<jsize>(text.size()), reinterpret_cast<const jbyte*>(text.data()));
    return result;
}

// --- Timeline do AE (EngineAeTimeline.cpp): marcas com duração/comentário,
// marcas de camada, escalar/easy ease, área de trabalho, alinhar --------------
namespace {
/// UTF-8 da tela; null ou grande demais = false.
bool ae_text(JNIEnv* env, jbyteArray bytes, std::string& out) {
    out.clear();
    if (!bytes) return true;
    const jsize size = env->GetArrayLength(bytes);
    if (size < 0 || static_cast<usize>(size) > kMaxMarkerText) return false;
    out.resize(static_cast<usize>(size));
    if (size) env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte*>(out.data()));
    return true;
}
jbyteArray ae_bytes(JNIEnv* env, const std::string& text) {
    jbyteArray result = env->NewByteArray(static_cast<jsize>(text.size()));
    if (result && !text.empty()) env->SetByteArrayRegion(result, 0, static_cast<jsize>(text.size()), reinterpret_cast<const jbyte*>(text.data()));
    return result;
}
std::vector<i64> ae_refs(JNIEnv* env, jlongArray references) {
    if (!references) return {};
    const jsize length = env->GetArrayLength(references);
    if (length <= 0 || length % 4 != 0 || length > 16384 * 4) return {};
    std::vector<jlong> packed(static_cast<usize>(length));
    env->GetLongArrayRegion(references, 0, length, packed.data());
    return std::vector<i64>(packed.begin(), packed.end());
}
} // namespace

AUREA_JNI jboolean AUREA_FN(nativeEditMarkerEx)(JNIEnv* env, jclass, jlong handle, jlong from, jlong to, jint color,
                                               jbyteArray label, jlong duration, jbyteArray comment) {
    NativeContext* c = ctx_of(handle);
    std::string l, m;
    if (!c || !ae_text(env, label, l) || !ae_text(env, comment, m)) return JNI_FALSE;
    return c->engine.edit_marker_ex(from, to, static_cast<u32>(color), l, duration, m) ? JNI_TRUE : JNI_FALSE;
}

/// Comentário da marca da composição (null = não há marca); `durationOut[0]` = duração.
AUREA_JNI jbyteArray AUREA_FN(nativeMarkerDetails)(JNIEnv* env, jclass, jlong handle, jlong frame, jlongArray durationOut) {
    NativeContext* c = ctx_of(handle);
    i64 duration = 0;
    std::string comment;
    if (!c || !c->engine.marker_details(frame, duration, comment)) return nullptr;
    if (durationOut && env->GetArrayLength(durationOut) > 0) {
        const jlong d = duration;
        env->SetLongArrayRegion(durationOut, 0, 1, &d);
    }
    return ae_bytes(env, comment);
}

AUREA_JNI jboolean AUREA_FN(nativeEditLayerMarker)(JNIEnv* env, jclass, jlong handle, jlong layer, jlong from, jlong to,
                                                  jint color, jbyteArray label, jlong duration, jbyteArray comment) {
    NativeContext* c = ctx_of(handle);
    std::string l, m;
    if (!c || !ae_text(env, label, l) || !ae_text(env, comment, m)) return JNI_FALSE;
    return c->engine.edit_layer_marker(static_cast<u64>(layer), from, to, static_cast<u32>(color), l, duration, m)
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveLayerMarker)(JNIEnv*, jclass, jlong handle, jlong layer, jlong from, jlong to) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.move_layer_marker(static_cast<u64>(layer), from, to) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeDeleteLayerMarker)(JNIEnv*, jclass, jlong handle, jlong layer, jlong frame) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.delete_layer_marker(static_cast<u64>(layer), frame) ? JNI_TRUE : JNI_FALSE;
}

/// Todas as marcas de camada: id, quadro, duração, cor (4 por marca). Devolve o total.
AUREA_JNI jint AUREA_FN(nativeQueryAllLayerMarkers)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const jsize len = env->GetArrayLength(out);
    std::vector<i64> tmp(static_cast<usize>(len));
    const u32 total = c->engine.query_all_layer_markers(tmp.data(), static_cast<u32>(len / 4));
    const jsize copy = std::min<jsize>(len, static_cast<jsize>(std::min<u32>(total, static_cast<u32>(len / 4)) * 4));
    if (copy > 0) env->SetLongArrayRegion(out, 0, copy, reinterpret_cast<const jlong*>(tmp.data()));
    return static_cast<jint>(total);
}

/// Nome e comentário da marca da camada separados por um byte 0 (null = não há).
AUREA_JNI jbyteArray AUREA_FN(nativeLayerMarkerText)(JNIEnv* env, jclass, jlong handle, jlong layer, jlong frame) {
    NativeContext* c = ctx_of(handle);
    std::string label, comment;
    if (!c || !c->engine.layer_marker_text(static_cast<u64>(layer), frame, label, comment)) return nullptr;
    return ae_bytes(env, label + std::string(1, '\0') + comment);
}

AUREA_JNI jint AUREA_FN(nativeScaleKeyframeSelection)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray references,
                                                     jlong anchor, jdouble factor) {
    NativeContext* c = ctx_of(handle);
    const std::vector<i64> refs = ae_refs(env, references);
    if (!c || refs.empty()) return 0;
    return static_cast<jint>(c->engine.scale_keyframe_selection(static_cast<u64>(layer), refs.data(),
                                                                static_cast<u32>(refs.size() / 4), anchor, factor));
}

AUREA_JNI jint AUREA_FN(nativeEaseKeyframeSelection)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray references, jint mode) {
    NativeContext* c = ctx_of(handle);
    const std::vector<i64> refs = ae_refs(env, references);
    if (!c || refs.empty() || mode < 0) return 0;
    return static_cast<jint>(c->engine.ease_keyframe_selection(static_cast<u64>(layer), refs.data(),
                                                               static_cast<u32>(refs.size() / 4), static_cast<u32>(mode)));
}

AUREA_JNI jboolean AUREA_FN(nativeSetWorkArea)(JNIEnv*, jclass, jlong handle, jlong in, jlong out) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_work_area(in, out) ? JNI_TRUE : JNI_FALSE;
}

/// `out` = [início, fim) efetivos; true = há uma área menor que a composição.
AUREA_JNI jboolean AUREA_FN(nativeQueryWorkArea)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 2) return JNI_FALSE;
    i64 in = 0, end = 0;
    const bool has = c->engine.query_work_area(in, end);
    const jlong v[2] = {in, end};
    env->SetLongArrayRegion(out, 0, 2, v);
    return has ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeTrimToWorkArea)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.trim_composition_to_work_area() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI void AUREA_FN(nativeSetExportWorkAreaOnly)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_export_work_area_only(on == JNI_TRUE);
}

AUREA_JNI jint AUREA_FN(nativeAlignLayers)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jint mode) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    if (!c || v.empty() || mode < 0) return 0;
    return static_cast<jint>(c->engine.align_layers(v.data(), static_cast<u32>(v.size()), static_cast<u32>(mode)));
}

// --- Lote K (AE): assistentes de keyframe, Lift/Extract e Motion Sketch -------
AUREA_JNI jint AUREA_FN(nativeLiftWorkArea)(JNIEnv*, jclass, jlong handle, jboolean extract) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.lift_work_area(extract == JNI_TRUE)) : 0;
}

/// 0 inverter no tempo, 1 escala exponencial, 2 suavizar (`amount` = tolerância),
/// 3 converter expressão (referências vazias = todas as trilhas com expressão),
/// 10 + modo = bits temporais (Engine::kKeyMode*).
AUREA_JNI jint AUREA_FN(nativeKeyAssistant)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray references,
                                            jint op, jfloat amount) {
    NativeContext* c = ctx_of(handle);
    const std::vector<i64> refs = references ? ae_refs(env, references) : std::vector<i64>{};
    if (!c || op < 0) return 0;
    const u64 id = static_cast<u64>(layer);
    const u32 n = static_cast<u32>(refs.size() / 4);
    if (op == 3) return static_cast<jint>(c->engine.bake_expression_keyframes(id, n ? refs.data() : nullptr, n));
    if (refs.empty()) return 0;
    switch (op) {
        case 0: return static_cast<jint>(c->engine.time_reverse_keyframe_selection(id, refs.data(), n));
        case 1: return static_cast<jint>(c->engine.exponential_scale_keyframe_selection(id, refs.data(), n));
        case 2: return static_cast<jint>(c->engine.smooth_keyframe_selection(id, refs.data(), n, amount));
        default: break;
    }
    if (op >= 10 && op <= 14) return static_cast<jint>(c->engine.set_keyframe_temporal_mode(id, refs.data(), n, static_cast<u32>(op - 10)));
    return 0;
}

/// Bits dos escolhidos: E nos 8 de baixo, OU nos 8 seguintes.
AUREA_JNI jint AUREA_FN(nativeQueryKeyframeFlags)(JNIEnv* env, jclass, jlong handle, jlong layer, jlongArray references) {
    NativeContext* c = ctx_of(handle);
    const std::vector<i64> refs = ae_refs(env, references);
    if (!c || refs.empty()) return 0;
    return static_cast<jint>(c->engine.query_keyframe_flags(static_cast<u64>(layer), refs.data(), static_cast<u32>(refs.size() / 4)));
}

/// Motion Sketch: `samples` = (quadro da composição, x, y) em trincas.
AUREA_JNI jint AUREA_FN(nativeSetPositionKeys)(JNIEnv* env, jclass, jlong handle, jlong layer, jdoubleArray samples,
                                               jdouble captureSpeed, jfloat smoothing) {
    NativeContext* c = ctx_of(handle);
    if (!c || !samples) return 0;
    const jsize len = env->GetArrayLength(samples);
    if (len < 6 || len % 3 != 0 || len > (1 << 20) * 3) return 0;
    std::vector<f64> v(static_cast<usize>(len));
    env->GetDoubleArrayRegion(samples, 0, len, v.data());
    return static_cast<jint>(c->engine.set_position_keys(static_cast<u64>(layer), v.data(), static_cast<u32>(len / 3),
                                                         captureSpeed, smoothing));
}

/// 1.1.1 Motion Sculpt: `samples` = (segundos desde o começo, x, y no espaço do pai) em trincas;
/// `options` = Engine::kMotionSculptOptions valores; `out` (pode ser nulo) recebe o caminho e os keys.
/// Na câmera, os novos takes usam ângulos de cena; os antigos ainda usam pixels da composição.
AUREA_JNI jint AUREA_FN(nativeMotionSculpt)(JNIEnv* env, jclass, jlong handle, jlong layer, jdoubleArray samples,
                                            jdoubleArray options, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !samples || !options) return 0;
    const jsize len = env->GetArrayLength(samples);
    const jsize olen = env->GetArrayLength(options);
    if (len < 6 || len % 3 != 0 || len > (1 << 20) * 3 || olen < static_cast<jsize>(Engine::kMotionSculptLegacyOptions)) return 0;
    std::vector<f64> v(static_cast<usize>(len)), o(static_cast<usize>(olen));
    env->GetDoubleArrayRegion(samples, 0, len, v.data());
    env->GetDoubleArrayRegion(options, 0, olen, o.data());
    const jsize cap = out ? env->GetArrayLength(out) : 0;
    std::vector<f32> buffer(static_cast<usize>(cap));
    const u32 n = c->engine.motion_sculpt(static_cast<u64>(layer), v.data(), static_cast<u32>(len / 3), o.data(),
                                          static_cast<u32>(olen), cap > 0 ? buffer.data() : nullptr, static_cast<u32>(cap));
    if (cap > 0 && n > 0 && n <= static_cast<u32>(cap)) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n), buffer.data());
    return static_cast<jint>(n);
}

AUREA_JNI jboolean AUREA_FN(nativeCameraSculptSample)(JNIEnv* env, jclass, jlong handle, jlong layer,
                                                      jint first, jfloat x, jfloat y, jdoubleArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 2) return JNI_FALSE;
    f64 sample[2];
    if (!c->engine.camera_sculpt_sample(static_cast<u64>(layer), first, x, y, sample)) return JNI_FALSE;
    env->SetDoubleArrayRegion(out, 0, 2, sample);
    return JNI_TRUE;
}

AUREA_JNI jint AUREA_FN(nativeCameraSculptOverlay)(JNIEnv* env, jclass, jlong handle, jlong layer,
                                                  jint first, jint frames, jdoubleArray samples, jint sampleCount,
                                                  jfloat orbitRange, jfloat intensity, jboolean showKeyedPath,
                                                  jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    constexpr jint kMaxPoints = 512;
    if (!c || !out || sampleCount < 0 || sampleCount > kMaxPoints ||
        (sampleCount != 0 && (!samples || env->GetArrayLength(samples) / 3 < sampleCount))) return 0;
    std::array<f64, kMaxPoints * 3> angles;
    std::array<f32, 5 + kMaxPoints * 2> overlay;
    if (sampleCount != 0) env->GetDoubleArrayRegion(samples, 0, sampleCount * 3, angles.data());
    const u32 capacity = static_cast<u32>(std::min<jsize>(env->GetArrayLength(out), static_cast<jsize>(overlay.size())));
    const u32 written = c->engine.camera_sculpt_overlay(static_cast<u64>(layer), first, frames,
        sampleCount > 0 ? angles.data() : nullptr, static_cast<u32>(sampleCount), orbitRange, intensity,
        showKeyedPath == JNI_TRUE, overlay.data(), capacity);
    if (written == 0 || written > capacity) return 0;
    env->SetFloatArrayRegion(out, 0, static_cast<jsize>(written), overlay.data());
    return static_cast<jint>(written);
}

/// [partes, kMotionSculptOptions opções, amostras…] da gravação guardada na camada; null = nenhuma.
AUREA_JNI jdoubleArray AUREA_FN(nativeMotionSculptTake)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    constexpr u32 kO = Engine::kMotionSculptOptions;
    f64 o[kO]{};
    const u32 n = c->engine.motion_sculpt_take(static_cast<u64>(layer), o, kO, nullptr, 0);
    if (n < 6) return nullptr;
    std::vector<f64> v(1 + kO + n);
    u32 parts = 0;
    const u32 got = c->engine.motion_sculpt_take(static_cast<u64>(layer), v.data() + 1, kO, v.data() + 1 + kO, n, &parts);
    if (got != n) return nullptr;
    v[0] = static_cast<f64>(parts);
    jdoubleArray out = env->NewDoubleArray(static_cast<jsize>(v.size()));
    if (out) env->SetDoubleArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}

AUREA_JNI jlong AUREA_FN(nativeDetectBeats)(JNIEnv* env, jclass, jlong handle, jlong layerId, jdoubleArray bpmOut) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    f64 bpm = 0.0;
    const Result<u32> r = c->engine.detect_beats(static_cast<u64>(layerId), &bpm);
    if (bpmOut && env->GetArrayLength(bpmOut) > 0) env->SetDoubleArrayRegion(bpmOut, 0, 1, &bpm);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

// Ferramentas de som (EngineAudioTools.cpp).
AUREA_JNI jlong AUREA_FN(nativeDuckAudio)(JNIEnv*, jclass, jlong handle, jlong music, jlong voice, jfloat amountDb, jfloat sensitivity, jfloat down, jfloat up) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u32> r = c->engine.duck_audio(static_cast<u64>(music), static_cast<u64>(voice), amountDb, sensitivity, down, up);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jint AUREA_FN(nativeExportAudioFile)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return static_cast<jint>(Errc::InvalidState);
    return static_cast<jint>(c->engine.export_audio_file(to_string(env, path)).code());
}

// Limpeza de som (EngineAudioClean.cpp).
AUREA_JNI jint AUREA_FN(nativeCleanLayerAudio)(JNIEnv* env, jclass, jlong handle, jlong layerId, jfloat denoise, jfloat voice, jstring folder) {
    NativeContext* c = ctx_of(handle);
    if (!c || !folder) return static_cast<jint>(Errc::InvalidState);
    return static_cast<jint>(c->engine.clean_layer_audio(static_cast<u64>(layerId), denoise, voice, to_string(env, folder)).code());
}

AUREA_JNI jint AUREA_FN(nativeSplitLayerVoice)(JNIEnv* env, jclass, jlong handle, jlong layerId, jstring folder, jstring voiceName, jstring musicName) {
    NativeContext* c = ctx_of(handle);
    if (!c || !folder || !voiceName || !musicName) return static_cast<jint>(Errc::InvalidState);
    return static_cast<jint>(c->engine.split_layer_voice(static_cast<u64>(layerId), to_string(env, folder), to_string(env, voiceName),
                                                         to_string(env, musicName), nullptr).code());
}

AUREA_JNI jfloat AUREA_FN(nativeAudioCleanProgress)(JNIEnv*, jclass, jlong handle, jboolean cancel) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -1.0f;
    if (cancel) c->engine.cancel_audio_clean();
    return c->engine.audio_clean_progress();
}

AUREA_JNI jboolean AUREA_FN(nativeAudioCleanState)(JNIEnv* env, jclass, jlong handle, jlong layerId, jfloatArray out) {
    NativeContext* c = ctx_of(handle);
    Engine::AudioCleanState state;
    if (!c || !out || env->GetArrayLength(out) < 3 || !c->engine.audio_clean_state(static_cast<u64>(layerId), state)) return JNI_FALSE;
    const jfloat v[3] = {state.denoise, state.voice, state.stale ? 1.0f : 0.0f};
    env->SetFloatArrayRegion(out, 0, 3, v);
    return JNI_TRUE;
}

// Lote X do AE (EngineAeAssist.cpp, EngineAeTextOutline.cpp): id da camada criada ou -Errc.
AUREA_JNI jlong AUREA_FN(nativeAudioToKeyframes)(JNIEnv* env, jclass, jlong handle, jlong layerId, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const std::string label = name ? to_string(env, name) : std::string();
    const Result<u64> r = c->engine.audio_to_keyframes(static_cast<u64>(layerId), label.empty() ? nullptr : label.c_str());
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeTextToVector)(JNIEnv*, jclass, jlong handle, jlong layerId, jboolean asMasks) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.text_to_vector(static_cast<u64>(layerId), asMasks == JNI_TRUE);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jstring AUREA_FN(nativePlaybackReport)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle);
    return utf_string(env, c ? c->engine.playback_report().c_str() : "");
}
AUREA_JNI jlong AUREA_FN(nativeAudioPositionNs)(JNIEnv*, jclass, jlong handle) {
    auto* c = ctx_of(handle);
    return c ? c->engine.audio().position_ns() : 0;
}
AUREA_JNI jboolean AUREA_FN(nativeSetRawPlayback)(JNIEnv*, jclass, jlong handle, jboolean enabled) {
    auto* c = ctx_of(handle); return c && c->engine.set_raw_playback(enabled == JNI_TRUE);
}
AUREA_JNI void AUREA_FN(nativeSetSceneEditor)(JNIEnv*, jclass, jlong handle, jboolean enabled, jfloat yaw, jfloat pitch, jfloat distance) {
    if (auto* c = ctx_of(handle)) c->engine.set_scene_editor(enabled == JNI_TRUE, yaw, pitch, distance);
}
AUREA_JNI jdouble AUREA_FN(nativePlayheadPrecise)(JNIEnv*, jclass, jlong handle) {
    auto* c = ctx_of(handle); return c ? c->engine.playhead_precise() : 0.0;
}
AUREA_JNI void AUREA_FN(nativeSetDetailGpuTimers)(JNIEnv*, jclass, jlong handle, jboolean enabled) {
    if (auto* c = ctx_of(handle)) c->engine.set_detail_gpu_timers(enabled == JNI_TRUE);
}
AUREA_JNI void AUREA_FN(nativeSetDefaultNames)(JNIEnv* env, jclass, jobjectArray names) {
    aurea::set_default_names(jni_string_list(env, names));
}
AUREA_JNI void AUREA_FN(nativePanSceneView)(JNIEnv*, jclass, jlong handle, jfloat dx, jfloat dy) {
    if (auto* c = ctx_of(handle)) c->engine.pan_scene_view(dx, dy);
}
AUREA_JNI void AUREA_FN(nativeResetScenePan)(JNIEnv*, jclass, jlong handle) {
    if (auto* c = ctx_of(handle)) c->engine.reset_scene_pan();
}
// Aurea PC (Cena 3D no jeito do Blender): órbita ortográfica, limite do pitch e enquadrar a seleção.
AUREA_JNI void AUREA_FN(nativeSetSceneViewOptions)(JNIEnv*, jclass, jlong handle, jboolean orthographic, jfloat pitchLimit) {
    if (auto* c = ctx_of(handle)) c->engine.set_scene_view_options(orthographic == JNI_TRUE, pitchLimit);
}
AUREA_JNI jboolean AUREA_FN(nativeFocusSceneView)(JNIEnv* env, jclass, jlong handle, jlongArray layers) {
    auto* c = ctx_of(handle);
    if (!c || !layers) return JNI_FALSE;
    const jsize n = env->GetArrayLength(layers);
    if (n <= 0 || n > 4096) return JNI_FALSE;
    std::vector<jlong> raw(static_cast<size_t>(n));
    env->GetLongArrayRegion(layers, 0, n, raw.data());
    std::vector<u64> ids;
    ids.reserve(raw.size());
    for (jlong v : raw) ids.push_back(static_cast<u64>(v));
    return c->engine.focus_scene_view(ids.data(), static_cast<u32>(ids.size())) ? JNI_TRUE : JNI_FALSE;
}
// Aurea PC, Cena 3D fase 1: uma porta para as consultas (caixas, pivôs, cursor 3D, câmera).
// op: 0 caixa da camada (out 26) · 1 caixa da cena (ids → out 6) · 2 enquadrar (ids, in[0] margem)
// 3 origem no mundo (out 3) · 4 passo do mundo → pai (in 3 → out 3)
// 5 girar em volta (in: eixo, graus, seguir, temPivô, pivô 3, pos 3, rot 3 → out pos 3 + rot 3)
// 6 ponto sob o ponteiro (in: x, y, superfícies, temPlano, plano 3 → out 3) · 7 projetar (in xyz… → out xy…)
// 8 alinhar a câmera à vista. Devolve 1 = feito, 0 = não.
AUREA_JNI jint AUREA_FN(nativeSceneOp)(JNIEnv* env, jclass, jlong handle, jint op, jlong layer, jlongArray layers,
                                       jfloatArray input, jfloatArray output) {
    auto* c = ctx_of(handle);
    if (!c) return 0;
    std::vector<u64> ids;
    if (layers) {
        const jsize n = env->GetArrayLength(layers);
        if (n > 0 && n <= 4096) {
            std::vector<jlong> raw(static_cast<size_t>(n));
            env->GetLongArrayRegion(layers, 0, n, raw.data());
            for (jlong v : raw) ids.push_back(static_cast<u64>(v));
        }
    }
    std::vector<f32> in, out;
    if (input) {
        const jsize n = env->GetArrayLength(input);
        if (n > 0 && n <= 65536) { in.resize(static_cast<size_t>(n)); env->GetFloatArrayRegion(input, 0, n, in.data()); }
    }
    const jsize outSize = output ? env->GetArrayLength(output) : 0;
    if (outSize > 0 && outSize <= 65536) out.assign(static_cast<size_t>(outSize), 0.0f);
    bool ok = false;
    Engine& e = c->engine;
    const u64 id = static_cast<u64>(layer);
    switch (op) {
        case 0: ok = out.size() >= Engine::kLayerBoundsFloats && e.query_layer_bounds(id, out.data(), static_cast<u32>(out.size())); break;
        case 1: ok = out.size() >= 6 && e.query_scene_bounds(ids.empty() ? nullptr : ids.data(), static_cast<u32>(ids.size()), out.data()); break;
        case 2: ok = e.frame_scene_view(ids.empty() ? nullptr : ids.data(), static_cast<u32>(ids.size()), in.empty() ? 1.15f : in[0]); break;
        case 3: ok = out.size() >= 3 && e.query_layer_world_origin(id, out.data()); break;
        case 4: ok = in.size() >= 3 && out.size() >= 3 && e.scene_world_delta_to_parent(id, in.data(), out.data()); break;
        case 5: ok = in.size() >= 13 && out.size() >= 6 && in[0] >= 0.0f && in[0] <= 6.0f
                    && e.scene_rotate_about(id, static_cast<u32>(in[0]), in[1], in[2] > 0.5f, in[3] > 0.5f ? in.data() + 4 : nullptr,
                                            in.data() + 7, in.data() + 10, out.data(), out.data() + 3); break;
        case 6: ok = in.size() >= 7 && out.size() >= 3
                    && e.scene_point_at(in[0], in[1], in[3] > 0.5f ? in.data() + 4 : nullptr, in[2] > 0.5f, out.data()); break;
        case 7: {
            const u32 n = static_cast<u32>(std::min(in.size() / 3, out.size() / 2));
            ok = n > 0;
            if (ok) (void)e.project_scene_points(in.data(), n, out.data());
            break;
        }
        case 8: ok = e.align_camera_to_scene_view(id); break;
        default: break;
    }
    if (ok && !out.empty()) env->SetFloatArrayRegion(output, 0, static_cast<jsize>(out.size()), out.data());
    return ok ? 1 : 0;
}
AUREA_JNI jboolean AUREA_FN(nativeQuerySceneView)(JNIEnv* env, jclass, jlong handle, jfloatArray out) {
    auto* c = ctx_of(handle);
    if (!c || !out || env->GetArrayLength(out) < 8) return JNI_FALSE;
    f32 v[8]{};
    c->engine.query_scene_view(v);
    env->SetFloatArrayRegion(out, 0, 8, v);
    return JNI_TRUE;
}
// 0.4.6: assistente de IA (assistant/Assistant.hpp): ferramentas, instruções e execução.
AUREA_JNI jbyteArray AUREA_FN(nativeAssistantTools)(JNIEnv* env, jclass) {
    return bytes_of(env, assistant::tools_json());
}
AUREA_JNI jbyteArray AUREA_FN(nativeAssistantSystemPrompt)(JNIEnv* env, jclass, jbyteArray language, jbyteArray version) {
    return bytes_of(env, assistant::system_prompt(utf8_of(env, language), utf8_of(env, version)));
}
AUREA_JNI jbyteArray AUREA_FN(nativeAssistantCall)(JNIEnv* env, jclass, jlong handle, jbyteArray name, jbyteArray args) {
    auto* c = ctx_of(handle);
    return bytes_of(env, c ? c->engine.assistant_call(utf8_of(env, name), utf8_of(env, args)) : std::string("{\"ok\":false,\"error\":\"engine unavailable\"}"));
}
// 0.4.6: vistas do palco como no After Effects (Engine::set_view_mode).
AUREA_JNI jboolean AUREA_FN(nativeSetViewMode)(JNIEnv*, jclass, jlong handle, jint mode) {
    auto* c = ctx_of(handle); return c && mode >= 0 && c->engine.set_view_mode(static_cast<u32>(mode));
}
AUREA_JNI jboolean AUREA_FN(nativeSetViewOrbit)(JNIEnv*, jclass, jlong handle, jfloat yaw, jfloat pitch, jfloat distance) {
    auto* c = ctx_of(handle); return c && c->engine.set_view_orbit(yaw, pitch, distance);
}
AUREA_JNI jfloatArray AUREA_FN(nativeQueryView)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle); if (!c) return nullptr;
    f32 v[5]{};
    c->engine.query_view(v);
    jfloatArray out = env->NewFloatArray(5);
    if (out) env->SetFloatArrayRegion(out, 0, 5, v);
    return out;
}
AUREA_JNI jlong AUREA_FN(nativeScenePick)(JNIEnv*, jclass, jlong handle, jfloat x, jfloat y, jfloat radius) {
    auto* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.scene_pick(x, y, radius)) : 0;
}
AUREA_JNI jint AUREA_FN(nativeSceneGuides)(JNIEnv* env, jclass, jlong handle, jfloatArray output) {
    auto* c = ctx_of(handle);
    if (!c || !output) return 0;
    f32 lines[256 * 5]{};
    const u32 capacity = std::min<u32>(256, static_cast<u32>(env->GetArrayLength(output)) / 5);
    const u32 count = c->engine.query_scene_guides(lines, capacity);
    if (count) env->SetFloatArrayRegion(output, 0, static_cast<jsize>(count * 5), lines);
    return static_cast<jint>(count);
}
AUREA_JNI jboolean AUREA_FN(nativeLayoutTransform)(JNIEnv*, jclass, jlong handle, jlong layer, jint property, jfloat value) {
    auto* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    Command command;
    command.type = CommandType::LayerLayoutTransform;
    command.shape_param = ShapeParamPayload{LayerId::unpack(static_cast<u64>(layer)), static_cast<u32>(property), value};
    const auto accepted = c->engine.submit_commands(&command, 1, nullptr, 0);
    c->engine.request_render();
    return accepted == 1 ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeAddLight)(JNIEnv*, jclass, jlong handle, jint kind) {
    auto* c = ctx_of(handle); if (!c) return -1;
    const auto id = c->engine.add_light(static_cast<u32>(kind));
    return id.ok() ? static_cast<jlong>(*id) : -1;
}
AUREA_JNI jboolean AUREA_FN(nativeLightInfo)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray output) {
    auto* c = ctx_of(handle); f32 values[11]{};
    if (!c || !output || env->GetArrayLength(output) < 10) return JNI_FALSE;
    const auto count = std::min<jsize>(11, env->GetArrayLength(output));
    if (!c->engine.query_light(static_cast<u64>(layer), values, static_cast<u32>(count))) return JNI_FALSE;
    env->SetFloatArrayRegion(output, 0, count, values); return JNI_TRUE;
}
AUREA_JNI jboolean AUREA_FN(nativeSetLightParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value) {
    auto* c = ctx_of(handle); if (!c) return JNI_FALSE;
    Command command; command.type = CommandType::LayerSetLightParam;
    command.shape_param = ShapeParamPayload{LayerId::unpack(static_cast<u64>(layer)), static_cast<u32>(param), value};
    return c->engine.submit_commands(&command, 1, nullptr, 0) == 1 ? JNI_TRUE : JNI_FALSE;
}

// Real Camera: thin matrix/status bridge. Keyframes and playback belong to C++.
AUREA_JNI jboolean AUREA_FN(nativeRealCameraStart)(JNIEnv*, jobject, jlong handle, jlong layer) {
    auto* c = ctx_of(handle);
    return c && c->engine.real_camera_start(static_cast<u64>(layer)).ok() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRealCameraRecord)(JNIEnv*, jobject, jlong handle, jboolean record) {
    auto* c = ctx_of(handle);
    return c && c->engine.real_camera_record(record == JNI_TRUE).ok() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRealCameraSample)(JNIEnv* env, jobject, jlong handle, jfloatArray pose,
                                                jlong timestampNs, jboolean positional, jfloat sensitivity, jboolean inverted) {
    auto* c = ctx_of(handle);
    if (!c || !pose || env->GetArrayLength(pose) != 16 || timestampNs <= 0) return JNI_FALSE;
    f32 values[16]{};
    env->GetFloatArrayRegion(pose, 0, 16, values);
    if (env->ExceptionCheck()) return JNI_FALSE;
    return c->engine.real_camera_sample(values, static_cast<u64>(timestampNs), positional == JNI_TRUE,
                                         sensitivity, inverted == JNI_TRUE).ok() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRealCameraHold)(JNIEnv*, jobject, jlong handle) {
    auto* c = ctx_of(handle);
    return c && c->engine.real_camera_hold().ok() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRealCameraRecenter)(JNIEnv*, jobject, jlong handle) {
    auto* c = ctx_of(handle);
    return c && c->engine.real_camera_recenter().ok() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jboolean AUREA_FN(nativeRealCameraWalk)(JNIEnv*, jobject, jlong handle, jfloat speed, jfloat depth) {
    auto* c = ctx_of(handle);
    return c && c->engine.real_camera_walk(speed, depth).ok() ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI void AUREA_FN(nativeRealCameraStop)(JNIEnv*, jobject, jlong handle) {
    if (auto* c = ctx_of(handle)) c->engine.real_camera_stop();
}
AUREA_JNI jlongArray AUREA_FN(nativeRealCameraStatus)(JNIEnv* env, jobject, jlong handle) {
    auto* c = ctx_of(handle);
    const auto status = c ? c->engine.real_camera_status() : Engine::RealCameraStatus{};
    const jlong values[4]{status.active ? 1 : 0, status.recording ? 1 : 0, status.lastFrame, status.positional ? 1 : 0};
    auto result = env->NewLongArray(4);
    if (result) env->SetLongArrayRegion(result, 0, 4, values);
    return result;
}

AUREA_JNI jlong AUREA_FN(nativeAddCamera)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.add_camera();
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

AUREA_JNI jboolean AUREA_FN(nativeSetCameraTarget)(JNIEnv*, jclass, jlong handle, jlong cameraLayer, jlong targetLayer) {
    auto* c = ctx_of(handle);
    return c && c->engine.set_camera_target(static_cast<u64>(cameraLayer), static_cast<u64>(targetLayer))
        ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeCameraTarget)(JNIEnv*, jclass, jlong handle, jlong cameraLayer) {
    auto* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.camera_target(static_cast<u64>(cameraLayer))) : 0;
}

// --- Lente da câmera 3D (ver Engine::query_camera_lens) ----------------------
/// 10 valores: mm, FOV°, DOF, foco (px), f/, desfoque ×, px/m, máscara de
/// trilhas com keyframe, câmera ativa, afeta camadas abaixo. Nine-value callers remain supported.
AUREA_JNI jboolean AUREA_FN(nativeQueryCameraLens)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray output) {
    auto* c = ctx_of(handle); f32 values[10]{};
    if (!c || !output || env->GetArrayLength(output) < 9 || !c->engine.query_camera_lens(static_cast<u64>(layer), values, 10)) return JNI_FALSE;
    env->SetFloatArrayRegion(output, 0, std::min<jsize>(10, env->GetArrayLength(output)), values); return JNI_TRUE;
}
/// Pick Focus: distância ao longo do eixo ótico até a superfície 3D sob o ponto
/// (px da composição). < 0 = nada 3D ali. Só mede; a UI grava com o comando.
AUREA_JNI jfloat AUREA_FN(nativePickFocusDistance)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat compX, jfloat compY) {
    auto* c = ctx_of(handle); if (!c) return -1.f;
    return c->engine.pick_focus_distance(static_cast<u64>(layer), compX, compY);
}
/// LayerSetCameraParam: 0 mm, 1 DOF (0/1), 2 distância de foco, 3 f/, 4 desfoque ×.
AUREA_JNI jboolean AUREA_FN(nativeSetCameraParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value) {
    auto* c = ctx_of(handle); if (!c) return JNI_FALSE;
    Command command; command.type = CommandType::LayerSetCameraParam;
    command.shape_param = ShapeParamPayload{LayerId::unpack(static_cast<u64>(layer)), static_cast<u32>(param), value};
    const bool ok = c->engine.submit_commands(&command, 1, nullptr, 0) == 1;
    c->engine.request_render();
    return ok ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeAddNull)(JNIEnv*, jclass, jlong handle, jboolean threeD) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.add_null(threeD == JNI_TRUE);
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

/// "Vincular a novo nulo": id do nulo criado (≥ 0) ou `-Errc` em caso de falha.
AUREA_JNI jlong AUREA_FN(nativeParentToNewNull)(JNIEnv* env, jclass, jlong handle, jlongArray ids) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto v = jlongs(env, ids);
    const Result<u64> r = c->engine.parent_to_new_null(v.data(), static_cast<u32>(v.size()));
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

/// "Vincular selecionadas" (bug #9c): todas ao mesmo pai (0 = soltar), um passo
/// de desfazer. Quantas mudaram (≥ 1) ou `-Errc` em caso de recusa.
AUREA_JNI jint AUREA_FN(nativeSetParentMany)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jlong parent) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidState);
    const auto v = jlongs(env, ids);
    if (v.empty()) return -static_cast<jint>(Errc::InvalidArgument);
    const Result<u32> r = c->engine.set_parent_many(v.data(), static_cast<u32>(v.size()), static_cast<u64>(parent));
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}

/// "Escalonar": quantas camadas andaram (≥ 0) ou `-Errc` em caso de recusa.
AUREA_JNI jint AUREA_FN(nativeStaggerLayers)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jint stepFrames, jboolean keysOnly) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidState);
    const auto v = jlongs(env, ids);
    const Result<u32> r = c->engine.stagger_layers(v.data(), static_cast<u32>(v.size()), static_cast<i64>(stepFrames), keysOnly == JNI_TRUE);
    if (!r.ok()) return -static_cast<jint>(r.status().code());
    return static_cast<jint>(*r);
}

AUREA_JNI jint AUREA_FN(nativeArrangeLayerTimes)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jint mode, jlong playhead) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidState);
    const auto v = jlongs(env, ids);
    const auto r = c->engine.arrange_layer_times(v.data(), static_cast<u32>(v.size()),
        static_cast<LayerTimeArrangement>(mode), static_cast<i64>(playhead));
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}

AUREA_JNI jlong AUREA_FN(nativeExtractAudio)(JNIEnv*, jclass, jlong handle, jlong layerId) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const Result<u64> r = c->engine.extract_audio(static_cast<u64>(layerId));
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

AUREA_JNI jlong AUREA_FN(nativeImportImage)(JNIEnv* env, jclass, jlong handle, jobject rgba, jint width,
                                            jint height, jstring name, jstring source, jint orientation) {
    NativeContext* c = ctx_of(handle);
    if (!c || width <= 0 || height <= 0) return -static_cast<jlong>(Errc::InvalidArgument);
    const jlong bytes = static_cast<jlong>(width) * height * 4;
    const auto* pixels = pod_buffer<const u8>(env, rgba, bytes);
    if (!pixels) return -static_cast<jlong>(Errc::InvalidArgument);
    const std::string n = to_string(env, name);
    const std::string src = to_string(env, source);
    const Result<u64> r = c->engine.import_image(pixels, static_cast<u32>(width), static_cast<u32>(height), n.c_str(),
                                                 src.empty() ? nullptr : src.c_str(),
                                                 orientation >= 1 && orientation <= 8 ? static_cast<u8>(orientation) : u8{1});
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

// 1.1.6: o AureaMCP liga o recorte das bordas transparentes do PNG em volta do import.
AUREA_JNI void AUREA_FN(nativeSetImportTrimTransparent)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_import_trim_transparent(on == JNI_TRUE);
}

AUREA_JNI jint AUREA_FN(nativeImportsTrimmed)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.imports_trimmed()) : 0;
}

// =============================================================================
// Modelo 3D (glTF/GLB). Chamado numa thread de fundo; progresso e cancelamento
// pelas duas funções abaixo, de qualquer thread.
// =============================================================================
/// Memória medida pelo Kotlin AGORA (ActivityManager.MemoryInfo):
/// [totalMem, availMem, isLowRamDevice (0/1)]. Ausente = a da sondagem do início.
static scene3d::DeviceMemoryHint read_memory_hint(JNIEnv* env, jlongArray memory) {
    scene3d::DeviceMemoryHint h;
    if (!memory || env->GetArrayLength(memory) < 3) return h;
    jlong v[3] = {0, 0, 0};
    env->GetLongArrayRegion(memory, 0, 3, v);
    h.totalBytes = v[0] > 0 ? static_cast<u64>(v[0]) : 0;
    h.availableBytes = v[1] > 0 ? static_cast<u64>(v[1]) : 0;
    h.lowRam = v[2] != 0;
    return h;
}

AUREA_JNI jlong AUREA_FN(nativeImportModel)(JNIEnv* env, jclass, jlong handle, jstring path, jstring name,
                                            jobjectArray detailOut, jint quality, jlongArray memory) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    ModelImport req;
    req.path = to_string(env, path);
    req.displayName = to_string(env, name);
    req.quality = static_cast<scene3d::ModelQuality>(std::clamp<jint>(quality, 0, 2));
    req.memory = read_memory_hint(env, memory);
    c->importProgress.cancel.store(false);
    c->importProgress.phase.store(scene3d::ImportPhase::Queued);
    c->importProgress.fraction.store(0.0f);
    std::string detail;
    const Result<u64> r = c->engine.import_model(req, &c->importProgress, &detail);
    if (detailOut && env->GetArrayLength(detailOut) > 0) {
        jstring d = utf_string(env, detail.c_str());
        env->SetObjectArrayElement(detailOut, 0, d);
        env->DeleteLocalRef(d);
    }
    if (!r.ok()) return -static_cast<jlong>(r.status().code());
    return static_cast<jlong>(*r);
}

/// "Otimizar modelo": custo do arquivo e o que cabe neste aparelho, ANTES do
/// import. Layout (kModelPlanSlots), lido por AureaEngine.ModelPlan:
///   0 válido · 1 exato · 2 pesado · 3 pesado demais · 4 recomendada
///   5 triângulos · 6 vértices · 7 texturas · 8 maior lado de textura
///   9 orçamento (bytes) · 10..12 cabe (Original, Equilibrado, Leve)
///   13..15 pico estimado · 16..18 triângulos que ficam · 19..21 teto de textura
AUREA_JNI jlongArray AUREA_FN(nativeInspectModel)(JNIEnv* env, jclass, jlong handle, jstring path, jlongArray memory) {
    constexpr jsize kModelPlanSlots = 22;
    jlong v[kModelPlanSlots] = {};
    if (NativeContext* c = ctx_of(handle)) {
        const scene3d::ModelPlan plan = c->engine.inspect_model(to_string(env, path), read_memory_hint(env, memory));
        v[0] = plan.cost.valid;
        v[1] = plan.cost.exact;
        v[2] = plan.heavy;
        v[3] = plan.tooHeavy;
        v[4] = static_cast<jlong>(plan.recommended);
        v[5] = static_cast<jlong>(plan.cost.triangles);
        v[6] = static_cast<jlong>(plan.cost.vertices);
        v[7] = plan.cost.textures;
        v[8] = plan.cost.largestTextureSide;
        v[9] = static_cast<jlong>(plan.budget[0].memoryBytes);
        for (u32 q = 0; q < scene3d::kModelQualityCount; ++q) {
            v[10 + q] = plan.fits[q];
            v[13 + q] = static_cast<jlong>(plan.peakBytes[q]);
            v[16 + q] = static_cast<jlong>(plan.keptTriangles[q]);
            v[19 + q] = plan.budget[q].maxTextureSize;
        }
    }
    jlongArray out = env->NewLongArray(kModelPlanSlots);
    if (out) env->SetLongArrayRegion(out, 0, kModelPlanSlots, v);
    return out;
}

/// O último import de modelo: [triângulos do arquivo, que ficaram, texturas
/// reduzidas, texturas puladas, qualidade].
AUREA_JNI jlongArray AUREA_FN(nativeLastModelImport)(JNIEnv* env, jclass, jlong handle) {
    jlong v[5] = {};
    if (NativeContext* c = ctx_of(handle)) {
        const ModelImportReport r = c->engine.last_model_import();
        v[0] = r.sourceTriangles;
        v[1] = r.triangles;
        v[2] = r.texturesReduced;
        v[3] = r.texturesSkipped;
        v[4] = static_cast<jlong>(r.quality);
    }
    jlongArray out = env->NewLongArray(5);
    if (out) env->SetLongArrayRegion(out, 0, 5, v);
    return out;
}

/// Texturas/.mtl que o modelo da layer referencia e não achou, uma por linha.
AUREA_JNI jstring AUREA_FN(nativeModelMissingTextures)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::string joined;
    if (c) {
        for (const std::string& name : c->engine.model_missing_textures(static_cast<u64>(layer))) joined += name + "\n";
    }
    return utf_string(env, joined.c_str());
}

/// Pasta do arquivo do modelo (com a barra no fim); vazio = não é modelo importado.
AUREA_JNI jstring AUREA_FN(nativeModelFolder)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    const std::string dir = c ? c->engine.model_folder(static_cast<u64>(layer)) : std::string{};
    return utf_string(env, dir.c_str());
}

/// Relê o modelo depois das texturas copiadas: ≥ 0 = quantas ainda faltam; < 0 = −código.
AUREA_JNI jint AUREA_FN(nativeReloadModelTextures)(JNIEnv* env, jclass, jlong handle, jlong layer, jobjectArray detailOut) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidState);
    std::string detail;
    const Result<u32> r = c->engine.reload_model_textures(static_cast<u64>(layer), &detail);
    if (detailOut && env->GetArrayLength(detailOut) > 0) {
        jstring d = utf_string(env, detail.c_str());
        env->SetObjectArrayElement(detailOut, 0, d);
        env->DeleteLocalRef(d);
    }
    if (!r.ok()) return -static_cast<jint>(r.status().code());
    return static_cast<jint>(*r);
}

/// Etapa (ImportPhase) × 1000 + fração × 1000 da etapa.
AUREA_JNI jint AUREA_FN(nativeImportModelProgress)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const u32 phase = static_cast<u32>(c->importProgress.phase.load());
    const f32 f = std::clamp(c->importProgress.fraction.load(), 0.0f, 0.999f);
    return static_cast<jint>(phase * 1000 + static_cast<u32>(f * 1000.0f));
}

AUREA_JNI void AUREA_FN(nativeCancelModelImport)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->importProgress.cancel.store(true);
}

// =============================================================================
// Projeto
// =============================================================================
AUREA_JNI jboolean AUREA_FN(nativeNewProject)(JNIEnv* env, jclass, jlong handle, jint width, jint height,
                                              jdouble fps, jstring title, jfloatArray background) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    const std::string t = to_string(env, title);
    // Fundo opcional (RGBA sRGB) da folha "Novo projeto"; nulo = preto.
    f32 bg[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const bool withBackground = background && env->GetArrayLength(background) >= 4;
    if (withBackground) env->GetFloatArrayRegion(background, 0, 4, bg);
    return c->engine.new_project(static_cast<u32>(width), static_cast<u32>(height), static_cast<f64>(fps),
                                 t.c_str(), withBackground ? bg : nullptr).ok() ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeLoadProject)(JNIEnv* env, jclass, jlong handle, jstring path, jboolean light) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    const std::string p = to_string(env, path);
    return static_cast<jint>(c->engine.load_project(p.c_str(), light == JNI_TRUE).raw());
}

AUREA_JNI jint AUREA_FN(nativeSaveProject)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    if (!path) return static_cast<jint>(c->engine.autosave_project().raw());
    const std::string p = to_string(env, path);
    return static_cast<jint>(c->engine.save_project(p.c_str()).raw());
}

/// Sair do app / segundo plano: grava se houver qualquer mudança, sem as regras
/// do autosave. -1 = já estava limpo (nada escrito); senão o código Errc.
AUREA_JNI jint AUREA_FN(nativeSaveProjectIfDirty)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    bool saved = false;
    const Status s = c->engine.save_project_if_dirty(&saved);
    if (s.ok() && !saved) return -1;
    return static_cast<jint>(s.raw());
}

/// Bits de Engine::LoadNotice da última abertura (0 = abriu limpo); nos 16
/// bits de cima, quantos assets faltaram. A UI avisa em vez de esconder.
AUREA_JNI jint AUREA_FN(nativeLoadNotice)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return 0;
    const u32 missing = std::min<u32>(c->engine.last_load_missing_assets(), 0x7FFFu);
    return static_cast<jint>((missing << 16) | (c->engine.last_load_notice() & 0xFFFFu));
}

AUREA_JNI jint AUREA_FN(nativeDiscardRecovery)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    c->engine.discard_recovery();
    return static_cast<jint>(Errc::Ok);
}

AUREA_JNI jint AUREA_FN(nativeRecoverSession)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    return static_cast<jint>(c->engine.recover_session().raw());
}

// =============================================================================
// Export (próxima fase: reusa o mesmo renderer)
// =============================================================================
/// `shortSide` = lado menor do vídeo (720/1080/1440/2160); `fps` 0 = o da
/// composição; `codec` 0 = H.264, 1 = HEVC; `bitrateMbps` 0 = automático;
/// `quality` 0 Baixa / 1 Normal / 2 Alta; `rateMode` 0 CBR / 1 VBR;
/// `safeMode` 0..2 = o modo de segurança que o motor sugeriu depois de o
/// encoder travar (export/ExportWatchdog.hpp).
/// As configurações do export de vídeo pedidas pela tela (a mesma montagem
/// para começar e para perguntar por um checkpoint: a chave tem de bater).
static ExportSettings video_export_settings(jint shortSide, jdouble fps, jint codec, jint bitrateMbps, jint aiUpscale,
                                            jboolean trimToContent, jint quality, jint rateMode, jint safeMode) {
    ExportSettings settings;
    settings.width = 0;
    settings.height = shortSide > 0 ? static_cast<u32>(shortSide) : 0;
    settings.fps = fps > 0.0 ? fps : 0.0;
    settings.videoCodec = codec == 1 ? ExportCodec::HEVC : ExportCodec::H264;
    settings.videoBitrateMbps = bitrateMbps > 0 ? static_cast<u32>(bitrateMbps) : 0;
    settings.aiUpscale = static_cast<u32>(aiUpscale);
    settings.trimToContent = trimToContent == JNI_TRUE;
    // Omega adicionar (área 08, P1-9): 0..2 = fichas antigas; 20..100 = porcentagem (BitratePolicy.hpp).
    settings.quality = static_cast<u32>(std::clamp<jint>(quality, 0, static_cast<jint>(kExportQualityPercentMax)));
    settings.rateMode = rateMode == 0 ? 0u : 1u;
    // O degrau da escada de tentativas (export/ExportAttempts.hpp); 0..2 = o encoder de antes.
    settings.safeMode = static_cast<u32>(std::clamp<jint>(safeMode, 0, static_cast<jint>(kExportAttemptMax)));
    settings.audioBitrateKbps = kExportAudioKbps;
    return settings;
}

AUREA_JNI jint AUREA_FN(nativeStartExport)(JNIEnv* env, jclass, jlong handle, jstring outputPath, jint shortSide,
                                           jdouble fps, jint codec, jint bitrateMbps, jint aiUpscale, jboolean trimToContent,
                                           jint quality, jint rateMode, jint safeMode) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    const std::string p = to_string(env, outputPath);
    const ExportSettings settings = video_export_settings(shortSide, fps, codec, bitrateMbps, aiUpscale, trimToContent,
                                                          quality, rateMode, safeMode);
    return static_cast<jint>(c->engine.start_export(settings, p.c_str()).raw());
}

/// Checkpoint de export que vale continuar para este pedido (o processo morreu
/// no meio do export anterior): [válido, quadro de onde continua, total de
/// quadros, degrau da escada que o gravou]. [0, 0, 0, 0] = nada a continuar.
AUREA_JNI jintArray AUREA_FN(nativeExportResumeCandidate)(JNIEnv* env, jclass, jlong handle, jint shortSide, jdouble fps,
                                                          jint codec, jint bitrateMbps, jint aiUpscale, jboolean trimToContent,
                                                          jint quality, jint rateMode) {
    jintArray out = env->NewIntArray(4);
    NativeContext* c = ctx_of(handle);
    if (!out || !c) return out;
    const ExportSettings settings = video_export_settings(shortSide, fps, codec, bitrateMbps, aiUpscale, trimToContent,
                                                          quality, rateMode, 0);
    const auto found = c->engine.export_resume_candidate(settings);
    const jint values[4]{found.valid ? 1 : 0, static_cast<jint>(found.resumeFrame), static_cast<jint>(found.totalFrames),
                         static_cast<jint>(found.safeMode)};
    env->SetIntArrayRegion(out, 0, 4, values);
    return out;
}

AUREA_JNI jint AUREA_FN(nativeRestartExport)(JNIEnv* env, jclass, jlong handle, jstring recoveryPath, jstring outputPath) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    const std::string recovery = to_string(env, recoveryPath), output = to_string(env, outputPath);
    return static_cast<jint>(c->engine.restart_export(recovery.c_str(), output.c_str()).raw());
}

/// A escada de tentativas do export (export/ExportAttempts.hpp): o próximo
/// degrau depois de uma falha. 0 = nada mais ajuda; bit 0x100 = esperar e
/// refazer o mesmo degrau. A mesma regra do iOS.
AUREA_JNI jint AUREA_FN(nativeExportNextAttempt)(JNIEnv*, jclass, jint attempt, jint code, jint failure, jboolean stalled,
                                                 jboolean tooLong, jint shortSide, jdouble fps, jboolean hevc, jboolean upscale) {
    const ExportRetryKind kind = export_retry_kind(code, static_cast<u32>(std::max<jint>(0, failure)), stalled == JNI_TRUE,
                                                   tooLong == JNI_TRUE);
    ExportRequestShape shape;
    shape.shortSide = static_cast<u32>(std::max<jint>(0, shortSide));
    shape.fps = fps > 0.0 ? fps : 0.0;
    shape.hevc = hevc == JNI_TRUE;
    shape.upscale = upscale == JNI_TRUE;
    // 0.5.2: com a memória das tentativas deste pedido (ExportAttemptLedger,
    // gravada pelo motor): falha determinística no mesmo ponto para a escada.
    return static_cast<jint>(ExportAttemptLedger::process().next(
        static_cast<u32>(std::clamp<jint>(attempt, 0, static_cast<jint>(kExportAttemptMax))), kind, shape));
}

/// O lado menor que o degrau exporta (`requested` 0 = o da composição).
AUREA_JNI jint AUREA_FN(nativeExportAttemptShortSide)(JNIEnv*, jclass, jint attempt, jint requested) {
    return static_cast<jint>(export_attempt_short_side(static_cast<u32>(std::clamp<jint>(attempt, 0, static_cast<jint>(kExportAttemptMax))),
                                                       static_cast<u32>(std::max<jint>(0, requested))));
}

/// A taxa de vídeo (bps) que o export usaria — a mesma regra do motor, para a
/// tela mostrar o tamanho estimado sem conta própria.
AUREA_JNI jlong AUREA_FN(nativeExportBitrateBps)(JNIEnv*, jclass, jint width, jint height, jdouble fps, jint codec,
                                                jint quality, jint customMbps) {
    // Omega adicionar (área 08, P1-9): `quality` 0..2 = fichas antigas; 20..100 = porcentagem.
    return static_cast<jlong>(export_video_bitrate_bps_code(static_cast<u32>(std::max(0, width)), static_cast<u32>(std::max(0, height)), fps,
        codec == 1 ? ExportCodec::HEVC : ExportCodec::H264, static_cast<u32>(std::clamp<jint>(quality, 0, static_cast<jint>(kExportQualityPercentMax))),
        static_cast<u32>(std::max(0, customMbps))));
}

// =============================================================================
// Omega adicionar (área 08): lote de importação, grupo vazio, projeto como
// camada e a regra de fps da exportação (EngineOmegaAdd.cpp, ExportRules.hpp).
// =============================================================================
/// fps da exportação Baixo (0) | Reduzido (1) | Cheio (2), em CENTÉSIMOS de fps.
AUREA_JNI jint AUREA_FN(nativeExportFpsOption)(JNIEnv*, jclass, jint fps100, jint option) {
    return static_cast<jint>(export_fps_option(static_cast<u32>(std::max(0, fps100)), static_cast<u32>(std::max(0, option))));
}

AUREA_JNI void AUREA_FN(nativeBeginImportBatch)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.begin_import_batch();
}

/// `placement` 0 = mesmo início, 1 = em sequência. Devolve as camadas que andaram, ou −Errc.
AUREA_JNI jint AUREA_FN(nativeEndImportBatch)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jint placement) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jint>(Errc::InvalidState);
    const auto v = ids ? jlongs(env, ids) : std::vector<u64>{};
    const auto r = c->engine.end_import_batch(v.data(), static_cast<u32>(v.size()),
        placement == 1 ? Engine::MediaBatchPlacement::Sequence : Engine::MediaBatchPlacement::SameStart);
    return r.ok() ? static_cast<jint>(*r) : -static_cast<jint>(r.status().code());
}

/// Duração da imagem (quadros) ou corte do vídeo (µs) da camada recém-importada. Errc.
AUREA_JNI jint AUREA_FN(nativeApplyImportTiming)(JNIEnv*, jclass, jlong handle, jlong layer, jlong durationFrames,
                                                 jlong sourceInUs, jlong sourceOutUs) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    return static_cast<jint>(c->engine.apply_import_timing(static_cast<u64>(layer), durationFrames, sourceInUs, sourceOutUs).raw());
}

/// Id da camada do grupo vazio, ou −Errc.
AUREA_JNI jlong AUREA_FN(nativeAddEmptyGroup)(JNIEnv* env, jclass, jlong handle, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const std::string label = name ? to_string(env, name) : std::string();
    const Result<u64> r = c->engine.add_empty_group(label.empty() ? nullptr : label.c_str());
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

/// Outro projeto como camada de grupo. Id da camada, ou −Errc (InvalidArgument = o próprio projeto).
AUREA_JNI jlong AUREA_FN(nativeInsertProjectAsLayer)(JNIEnv* env, jclass, jlong handle, jstring path, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const std::string file = to_string(env, path);
    const std::string label = name ? to_string(env, name) : std::string();
    const Result<u64> r = c->engine.insert_project_as_layer(file.c_str(), label.empty() ? nullptr : label.c_str());
    if (!r.ok()) AUREA_LOG_WARN("inserir projeto falhou: %s", std::string(r.status().message()).c_str());
    return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code());
}

/// O degrau do encoder de vídeo do último export (escada do FFmpegExportSink:
/// surface / buffer / legacy / software, e os que falharam antes): para o log
/// e o diagnóstico do relato de bug. Vazio = nenhum export neste processo.
AUREA_JNI jstring AUREA_FN(nativeLastExportEncoderPath)(JNIEnv* env, jclass) {
    char text[640]{};
    (void)last_export_encoder_path(text, sizeof(text));
    for (char& c : text) if (static_cast<unsigned char>(c) >= 0x80) c = '?';   // UTF-8 modificado: só ASCII
    return utf_string(env, text);
}

/// 0.5.3 (P2-1): a memória da escada de encoders entre aberturas do app
/// (FFmpegExportSink.hpp). `identity`: aparelho + versão do sistema + versão do
/// app; outra identidade apaga o que o arquivo guardava.
AUREA_JNI void AUREA_FN(nativeConfigureExportRungMemory)(JNIEnv* env, jclass, jstring path, jstring identity) {
    const std::string p = path ? to_string(env, path) : std::string{};
    const std::string id = identity ? to_string(env, identity) : std::string{};
    configure_export_rung_memory(p.c_str(), id.c_str());
}

/// O que a memória da escada guarda (uma nota por linha), para o relato local.
AUREA_JNI jstring AUREA_FN(nativeExportRungMemory)(JNIEnv* env, jclass) {
    char text[2048]{};
    (void)export_rung_memory_text(text, sizeof(text));
    for (char& c : text) if (static_cast<unsigned char>(c) >= 0x80) c = '?';
    return utf_string(env, text);
}

AUREA_JNI jboolean AUREA_FN(nativeExportUsesMotionBlur)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.query_export_uses_motion_blur() ? JNI_TRUE : JNI_FALSE;
}

/// O que um degrau da escada muda além do lado menor (0.2.7): o teto de
/// motion blur (0 = o do projeto; 1 = sem desfoque) e o de fps (0 = o pedido).
AUREA_JNI jint AUREA_FN(nativeExportAttemptBlurCap)(JNIEnv*, jclass, jint attempt) {
    return static_cast<jint>(export_attempt_plan(static_cast<u32>(std::clamp<jint>(attempt, 0, static_cast<jint>(kExportAttemptMax)))).blurCap);
}
AUREA_JNI jdouble AUREA_FN(nativeExportAttemptFpsCap)(JNIEnv*, jclass, jint attempt) {
    return export_attempt_plan(static_cast<u32>(std::clamp<jint>(attempt, 0, static_cast<jint>(kExportAttemptMax)))).fpsCap;
}

AUREA_JNI jlong AUREA_FN(nativeExportDuration)(JNIEnv*, jclass, jlong handle, jboolean trimToContent) {
    NativeContext* c = ctx_of(handle);
    return c ? c->engine.query_export_duration(trimToContent == JNI_TRUE) : 0;
}

AUREA_JNI jint AUREA_FN(nativeStartPreRender)(JNIEnv*, jclass, jlong handle, jint direction) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.start_prerender(direction < 0 ? -1 : 1).raw())
             : static_cast<jint>(Errc::InvalidState);
}

AUREA_JNI void AUREA_FN(nativeCancelPreRender)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (c) c->engine.cancel_prerender();
}

AUREA_JNI jint AUREA_FN(nativeStartGroupPreRender)(JNIEnv*, jclass, jlong handle, jlong layer, jint direction) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.start_prerender(direction < 0 ? -1 : 1, static_cast<u64>(layer)).raw())
             : static_cast<jint>(Errc::InvalidState);
}

AUREA_JNI jlongArray AUREA_FN(nativePreRenderProgress)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return env->NewLongArray(0);
    const auto p = c->engine.query_prerender_progress();
    const jlong values[] = {p.running ? 1 : 0, p.complete ? 1 : 0,
        static_cast<jlong>(p.framesDone), static_cast<jlong>(p.framesTotal),
        static_cast<jlong>(p.width), static_cast<jlong>(p.height), p.direction, p.error,
        static_cast<jlong>(p.diskBytes), static_cast<jlong>(p.residentBytes),
        // 1.0.2 Pre Render & Pre Export: trecho, qualidade e trechos desatualizados.
        static_cast<jlong>(p.firstFrame), static_cast<jlong>(p.endFrame),
        static_cast<jlong>(p.divisor), static_cast<jlong>(p.dirtySegments)};
    constexpr jsize n = static_cast<jsize>(sizeof(values) / sizeof(values[0]));
    jlongArray result = env->NewLongArray(n);
    if (result) env->SetLongArrayRegion(result, 0, n, values);
    return result;
}

// --- Pre Render & Pre Export (1.0.2, src/engine/EnginePreRenderRange.cpp) ------
/// 0 Início no cabeçote, 1 Fim no cabeçote, 2 Inteiro, 3 Limpar.
AUREA_JNI jboolean AUREA_FN(nativePreRenderRangeAction)(JNIEnv*, jclass, jlong handle, jint action) {
    NativeContext* c = ctx_of(handle);
    return c && action >= 0 && c->engine.prerender_range_action(static_cast<u32>(action)) ? JNI_TRUE : JNI_FALSE;
}

/// [in, out, effectiveIn, effectiveOut, loop, divisor, fps × 1000].
AUREA_JNI jlongArray AUREA_FN(nativePreRenderRange)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return env->NewLongArray(0);
    const auto r = c->engine.query_prerender_range();
    const jlong values[7] = {static_cast<jlong>(r.in), static_cast<jlong>(r.out), static_cast<jlong>(r.effectiveIn),
        static_cast<jlong>(r.effectiveOut), r.loop ? 1 : 0, static_cast<jlong>(r.divisor),
        static_cast<jlong>(std::llround(r.fps * 1000.0))};
    jlongArray result = env->NewLongArray(7);
    if (result) env->SetLongArrayRegion(result, 0, 7, values);
    return result;
}

AUREA_JNI void AUREA_FN(nativeSetPreRenderLoop)(JNIEnv*, jclass, jlong handle, jboolean on) {
    NativeContext* c = ctx_of(handle);
    if (c) c->engine.set_prerender_loop(on == JNI_TRUE);
}

AUREA_JNI void AUREA_FN(nativeSetPreRenderQuality)(JNIEnv*, jclass, jlong handle, jint divisor) {
    NativeContext* c = ctx_of(handle);
    if (c) c->engine.set_prerender_quality(divisor > 0 ? static_cast<u32>(divisor) : 0u);
}

/// [width, height, divisor, mode, fps × 1000, fitsSeconds × 1000, rangeSeconds × 1000,
///  bytesPerSecond, availableBytes, rangeBytes, fits].
AUREA_JNI jlongArray AUREA_FN(nativePreRenderFit)(JNIEnv* env, jclass, jlong handle, jint divisor, jint mode) {
    NativeContext* c = ctx_of(handle);
    if (!c) return env->NewLongArray(0);
    const auto f = c->engine.query_prerender_fit(divisor > 0 ? static_cast<u32>(divisor) : 0u, mode > 0 ? 1u : 0u);
    const auto milli = [](f64 v) { return static_cast<jlong>(std::llround(std::clamp(v, 0.0, 9.0e12) * 1000.0)); };
    const jlong values[11] = {static_cast<jlong>(f.width), static_cast<jlong>(f.height), static_cast<jlong>(f.divisor),
        static_cast<jlong>(f.mode), milli(f.fps), milli(f.fitsSeconds), milli(f.rangeSeconds),
        static_cast<jlong>(f.bytesPerSecond), static_cast<jlong>(f.availableBytes), static_cast<jlong>(f.rangeBytes),
        f.fits ? 1 : 0};
    jlongArray result = env->NewLongArray(11);
    if (result) env->SetLongArrayRegion(result, 0, 11, values);
    return result;
}

AUREA_JNI jint AUREA_FN(nativeStartPreRenderRange)(JNIEnv*, jclass, jlong handle, jint divisor) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.start_prerender_range(divisor > 0 ? static_cast<u32>(divisor) : 0u).raw())
             : static_cast<jint>(Errc::InvalidState);
}

AUREA_JNI jint AUREA_FN(nativeStartPreExport)(JNIEnv*, jclass, jlong handle, jint divisor) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.start_preexport(divisor > 0 ? static_cast<u32>(divisor) : 0u).raw())
             : static_cast<jint>(Errc::InvalidState);
}

AUREA_JNI void AUREA_FN(nativeCancelPreExport)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (c) c->engine.cancel_preexport();
}

/// [running, complete, stale, framesDone, framesTotal, in, out, width, height, divisor,
///  dirtySegments, fps × 1000, bytes, error]; o caminho vem em nativePreExportPath.
AUREA_JNI jlongArray AUREA_FN(nativePreExportStatus)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return env->NewLongArray(0);
    const auto s = c->engine.query_preexport();
    const jlong values[14] = {s.running ? 1 : 0, s.complete ? 1 : 0, s.stale ? 1 : 0,
        static_cast<jlong>(s.framesDone), static_cast<jlong>(s.framesTotal), static_cast<jlong>(s.in),
        static_cast<jlong>(s.out), static_cast<jlong>(s.width), static_cast<jlong>(s.height),
        static_cast<jlong>(s.divisor), static_cast<jlong>(s.dirtySegments),
        static_cast<jlong>(std::llround(s.fps * 1000.0)), static_cast<jlong>(s.bytes), s.error};
    jlongArray result = env->NewLongArray(14);
    if (result) env->SetLongArrayRegion(result, 0, 14, values);
    return result;
}

AUREA_JNI jstring AUREA_FN(nativePreExportPath)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "");
    const auto s = c->engine.query_preexport();
    return utf_string(env, s.complete ? s.path : "");
}

/// Trechos desatualizados [de, até) em pares, para a régua (mode 0 PreRender, 1 pré-export).
AUREA_JNI jlongArray AUREA_FN(nativePreRenderDirty)(JNIEnv* env, jclass, jlong handle, jint mode) {
    NativeContext* c = ctx_of(handle);
    if (!c) return env->NewLongArray(0);
    i64 pairs[64 * 2]{};
    const u32 n = std::min<u32>(64, c->engine.query_prerender_dirty(mode > 0 ? 1u : 0u, pairs, 64));
    jlongArray result = env->NewLongArray(static_cast<jsize>(n * 2));
    if (result && n) {
        jlong values[64 * 2];
        for (u32 i = 0; i < n * 2; ++i) values[i] = static_cast<jlong>(pairs[i]);
        env->SetLongArrayRegion(result, 0, static_cast<jsize>(n * 2), values);
    }
    return result;
}

AUREA_JNI jlong AUREA_FN(nativePreExportDiskBytes)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.preexport_disk_bytes()) : 0;
}

/// Export como imagem (export/ImageEncode.hpp). `format` 0 PNG do playhead,
/// 1 sequência PNG (.zip), 2 GIF; `shortSide` 0 = resolução da composição;
/// `maxWidth` largura máxima do GIF; `fps` 0 = padrão do formato.
namespace {
ImageExportSettings image_settings(jint format, jint shortSide, jint maxWidth, jdouble fps, jboolean trimToContent) {
    ImageExportSettings s;
    s.format = static_cast<ImageExportFormat>(std::clamp<jint>(format, 0, 3));   // 3 = WebP (1.2.5)
    s.shortSide = shortSide > 0 ? static_cast<u32>(shortSide) : 0u;
    s.maxWidth = maxWidth > 0 ? static_cast<u32>(maxWidth) : 0u;
    s.fps = fps > 0.0 ? fps : 0.0;
    s.trimToContent = trimToContent == JNI_TRUE;
    return s;
}
} // namespace

AUREA_JNI jint AUREA_FN(nativeStartImageExport)(JNIEnv* env, jclass, jlong handle, jstring outputPath, jint format,
                                                jint shortSide, jint maxWidth, jdouble fps, jboolean trimToContent) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    const std::string p = to_string(env, outputPath);
    return static_cast<jint>(c->engine.start_image_export(image_settings(format, shortSide, maxWidth, fps, trimToContent),
                                                          p.c_str()).raw());
}

/// O plano do export como imagem: [largura, altura, quadros, alfa (0/1),
/// bytes estimados, fps × 1000]. Nulo sem composição.
AUREA_JNI jlongArray AUREA_FN(nativeImageExportPlan)(JNIEnv* env, jclass, jlong handle, jint format, jint shortSide,
                                                     jint maxWidth, jdouble fps, jboolean trimToContent) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const ImageExportSettings s = image_settings(format, shortSide, maxWidth, fps, trimToContent);
    const ImageExportPlan plan = c->engine.query_image_export_plan(s);
    if (plan.width == 0) return nullptr;
    const jlong v[6] = {static_cast<jlong>(plan.width), static_cast<jlong>(plan.height), static_cast<jlong>(plan.frames),
                        plan.alpha ? 1 : 0,
                        static_cast<jlong>(estimate_image_export_bytes(s.format, plan.width, plan.height, plan.frames, plan.alpha)),
                        static_cast<jlong>(std::llround(plan.fps * 1000.0))};
    jlongArray out = env->NewLongArray(6);
    if (out) env->SetLongArrayRegion(out, 0, 6, v);
    return out;
}

AUREA_JNI jint AUREA_FN(nativeCancelExport)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return static_cast<jint>(Errc::InvalidState);
    return static_cast<jint>(c->engine.cancel_export().raw());
}

// =============================================================================
// AureaHyper (0.3.2) — aurea/hyper/Hyper.hpp. A receita vem empacotada num
// double[13] na ordem de HyperRecipe.pack() (Kotlin; o iOS usa a mesma ordem).
// =============================================================================
namespace {
constexpr jsize kHyperRecipeSlots = 13;

bool hyper_recipe_from(JNIEnv* env, jdoubleArray packed, hyper::Recipe& r) {
    if (!packed || env->GetArrayLength(packed) < kHyperRecipeSlots) return false;
    jdouble v[kHyperRecipeSlots]{};
    env->GetDoubleArrayRegion(packed, 0, kHyperRecipeSlots, v);
    for (jdouble& x : v) if (!std::isfinite(x)) x = 0.0;
    auto on = [](jdouble x) { return x >= 0.5; };
    r = hyper::Recipe{};
    r.upscale = static_cast<u32>(std::clamp(v[0], 0.0, 8.0));
    r.upscaleMode = static_cast<hyper::UpscaleMode>(std::lround(std::clamp(v[1], 0.0, 2.0)));
    r.denoise = static_cast<f32>(std::clamp(v[2], 0.0, 1.0));
    r.deblock = on(v[3]);
    r.deinterlace = static_cast<u8>(std::clamp(v[4], 0.0, 2.0));
    r.face = on(v[5]);
    r.faceStrength = static_cast<f32>(std::clamp(v[6], 0.0, 1.0));
    r.targetFps = std::clamp(v[7], 0.0, 240.0);
    r.slowMotion = static_cast<u32>(std::clamp(v[8], 1.0, 8.0));
    r.stabilize = on(v[9]);
    r.stabilizeStrength = static_cast<f32>(std::clamp(v[10], 0.0, 1.0));
    r.stabilizeToKeyframes = on(v[11]);
    r.path = static_cast<hyper::Path>(std::clamp(static_cast<int>(v[12]), 0, 3));
    r = hyper::sanitize(r);   // a faixa válida é do motor
    return true;
}

void hyper_json_escape(std::string& out, const std::string& in) {
    for (const char raw : in) {
        const auto ch = static_cast<unsigned char>(raw);
        if (ch == '"' || ch == '\\') { out += '\\'; out += static_cast<char>(ch); }
        else if (ch == '\n') out += "\\n";
        else if (ch < 0x20) out += ' ';
        else if (ch >= 0x80) out += '?';   // NewStringUTF pede UTF-8 modificado: só ASCII
        else out += static_cast<char>(ch);
    }
}
} // namespace

/// hyper_device_profile como JSON (os campos de hyper::DeviceProfile). BLOQUEIA ~1–10 s quando mede.
AUREA_JNI jstring AUREA_FN(nativeHyperDeviceProfile)(JNIEnv* env, jclass, jlong handle, jboolean remeasure) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const hyper::DeviceProfile p = c->engine.hyper_device_profile(remeasure == JNI_TRUE);
    auto finite = [](f32 x) { return std::isfinite(x) ? static_cast<double>(x) : 0.0; };
    char head[640];
    std::snprintf(head, sizeof(head),
        "{\"measured\":%s,\"abi64\":%s,\"freeRamBytes\":%llu,\"vulkan\":%s,\"vulkanFp16\":%s,\"gles3\":%s,"
        "\"npu\":%s,\"turboMsPerFrame\":%.3f,\"liteMsPerTile\":%.3f,\"thermalAfter\":%.3f,\"defaultPath\":%d,"
        "\"tile\":%u,\"tileMargin\":%u,\"backendNote\":\"",
        p.measured ? "true" : "false", p.abi64 ? "true" : "false", static_cast<unsigned long long>(p.freeRamBytes),
        p.vulkan ? "true" : "false", p.vulkanFp16 ? "true" : "false", p.gles3 ? "true" : "false", p.npu ? "true" : "false",
        finite(p.turboMsPerFrame), finite(p.liteMsPerTile), finite(p.thermalAfter), static_cast<int>(p.defaultPath),
        static_cast<unsigned>(p.tile), static_cast<unsigned>(p.tileMargin));
    std::string json = head;
    hyper_json_escape(json, p.backendNote);
    json += "\"}";
    return utf_string(env, json.c_str());
}

/// hyper_estimate: [s0, s1, s2, s3 (índice = Path), peakBytes, outW, outH, outFps]. Nulo sem motor.
AUREA_JNI jdoubleArray AUREA_FN(nativeHyperEstimate)(JNIEnv* env, jclass, jlong handle, jdoubleArray packed, jstring sourcePath) {
    NativeContext* c = ctx_of(handle);
    hyper::Recipe recipe;
    if (!c || !hyper_recipe_from(env, packed, recipe)) return nullptr;
    const std::string source = to_string(env, sourcePath);
    const hyper::Estimate e = c->engine.hyper_estimate(recipe, source.c_str());
    const jdouble v[8]{e.seconds[0], e.seconds[1], e.seconds[2], e.seconds[3], static_cast<jdouble>(e.peakBytes),
                       static_cast<jdouble>(e.outputWidth), static_cast<jdouble>(e.outputHeight), e.outputFps};
    jdoubleArray out = env->NewDoubleArray(8);
    if (out) env->SetDoubleArrayRegion(out, 0, 8, v);
    return out;
}

/// hyper_preview_frame: [antes RGBA, depois RGBA]; `size` = [status (Errc), largura, altura]. Nulo = falhou.
AUREA_JNI jobjectArray AUREA_FN(nativeHyperPreviewFrame)(JNIEnv* env, jclass, jlong handle, jdoubleArray packed, jstring sourcePath,
                                                       jdouble seconds, jint path, jintArray size) {
    NativeContext* c = ctx_of(handle);
    hyper::Recipe recipe;
    jint info[3]{static_cast<jint>(Errc::InvalidState), 0, 0};
    jobjectArray out = nullptr;
    if (c && hyper_recipe_from(env, packed, recipe)) {
        const std::string source = to_string(env, sourcePath);
        std::vector<u8> before, after;
        u32 w = 0, h = 0;
        const Status s = c->engine.hyper_preview_frame(recipe, source.c_str(), std::isfinite(seconds) ? std::max(0.0, seconds) : 0.0,
                                                       static_cast<hyper::Path>(std::clamp<jint>(path, 0, 3)), before, after, w, h);
        info[0] = static_cast<jint>(s.raw());
        const size_t bytes = static_cast<size_t>(w) * h * 4;
        if (s.ok() && w > 0 && h > 0 && before.size() >= bytes && after.size() >= bytes) {
            jclass byteArray = env->FindClass("[B");
            out = byteArray ? env->NewObjectArray(2, byteArray, nullptr) : nullptr;
            jbyteArray a = out ? env->NewByteArray(static_cast<jsize>(bytes)) : nullptr;
            jbyteArray b = a ? env->NewByteArray(static_cast<jsize>(bytes)) : nullptr;
            if (a && b) {
                env->SetByteArrayRegion(a, 0, static_cast<jsize>(bytes), reinterpret_cast<const jbyte*>(before.data()));
                env->SetByteArrayRegion(b, 0, static_cast<jsize>(bytes), reinterpret_cast<const jbyte*>(after.data()));
                env->SetObjectArrayElement(out, 0, a);
                env->SetObjectArrayElement(out, 1, b);
                info[1] = static_cast<jint>(w);
                info[2] = static_cast<jint>(h);
            } else {
                if (env->ExceptionCheck()) env->ExceptionClear();   // OutOfMemoryError: a prévia some, o app não
                out = nullptr;
                info[0] = static_cast<jint>(Errc::OutOfMemory);
            }
            if (a) env->DeleteLocalRef(a);
            if (b) env->DeleteLocalRef(b);
            if (byteArray) env->DeleteLocalRef(byteArray);
        }
    }
    if (size && env->GetArrayLength(size) >= 3) env->SetIntArrayRegion(size, 0, 3, info);
    return out;
}

/// start_hyper_job: o job da Home pelo export do motor (progresso e cancelamento do export).
AUREA_JNI jint AUREA_FN(nativeStartHyperJob)(JNIEnv* env, jclass, jlong handle, jstring sourcePath, jdoubleArray packed,
                                             jstring outputPath) {
    NativeContext* c = ctx_of(handle);
    hyper::Recipe recipe;
    if (!c) return static_cast<jint>(Errc::InvalidState);
    if (!hyper_recipe_from(env, packed, recipe)) return static_cast<jint>(Errc::InvalidArgument);
    const std::string source = to_string(env, sourcePath), output = to_string(env, outputPath);
    return static_cast<jint>(c->engine.start_hyper_job(source.c_str(), recipe, output.c_str()).raw());
}

/// hyper_job_steps: [estado por Step (0 na fila, 1 rodando, 2 feito, 3 não existe) ×8, ativo, rodando,
/// terminou, resultado (Errc), passagem, passagens, som mudo, progresso ×1000, caminho por Step ×8,
/// largura, altura, quadros de saída]. A leitura: HyperJobInfo.decode (Kotlin) / hyperJobSteps (iOS).
AUREA_JNI jintArray AUREA_FN(nativeHyperJobSteps)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    const hyper::JobSteps j = c->engine.hyper_job_steps();
    constexpr u32 k = hyper::kStepCount;
    constexpr jsize kSlots = static_cast<jsize>(k * 2 + 11);
    jint v[kSlots]{};
    for (u32 i = 0; i < k; ++i) {
        v[i] = !j.present[i] ? 3 : j.done[i] ? 2 : (j.running && static_cast<u32>(j.current) == i ? 1 : 0);
        v[k + 8 + i] = static_cast<jint>(j.paths[i]);
    }
    v[k + 0] = j.active ? 1 : 0;
    v[k + 1] = j.running ? 1 : 0;
    v[k + 2] = j.finished ? 1 : 0;
    v[k + 3] = static_cast<jint>(j.result);
    v[k + 4] = static_cast<jint>(j.pass);
    v[k + 5] = static_cast<jint>(j.passCount);
    v[k + 6] = j.audioMuted ? 1 : 0;
    v[k + 7] = static_cast<jint>(std::lround(std::clamp(std::isfinite(j.progress) ? j.progress : 0.0f, 0.0f, 1.0f) * 1000.0f));
    v[2 * k + 8] = static_cast<jint>(j.outputWidth);
    v[2 * k + 9] = static_cast<jint>(j.outputHeight);
    v[2 * k + 10] = static_cast<jint>(j.outputFrames);
    jintArray out = env->NewIntArray(kSlots);
    if (out) env->SetIntArrayRegion(out, 0, kSlots, v);
    return out;
}

/// A classificação do produto é comum às interfaces nativas.
AUREA_JNI jboolean AUREA_FN(nativeEffectRequiresHyper)(JNIEnv*, jclass, jint typeId) {
    return hyper::effect_requires_access(static_cast<u32>(typeId)) ? JNI_TRUE : JNI_FALSE;
}

/// 1.0.2: uma opção paga de um efeito grátis (Retime óptico › Neural (IA): AureaHyper).
AUREA_JNI jboolean AUREA_FN(nativeEffectOptionRequiresHyper)(JNIEnv*, jclass, jint typeId, jint paramIndex, jfloat value) {
    return hyper::effect_option_requires_access(static_cast<u32>(typeId), static_cast<u32>(paramIndex), value) ? JNI_TRUE : JNI_FALSE;
}

/// 0.5.4: criar texto 3D pede o mesmo acesso (hyper::text3d_requires_access).
AUREA_JNI jboolean AUREA_FN(nativeText3dRequiresHyper)(JNIEnv*, jclass) {
    return hyper::text3d_requires_access() ? JNI_TRUE : JNI_FALSE;
}

// 16/11/2026: assinaturas mensais. A tabela "efeito -> assinatura" e a regra de
// acesso vivem no motor (hyper::effect_product_id / has_access); o Kotlin só
// passa os produtos da conta.
AUREA_JNI jstring AUREA_FN(nativeEffectProductId)(JNIEnv* env, jclass, jint typeId) {
    const char* product = hyper::effect_product_id(static_cast<u32>(typeId));
    return product ? utf_string(env, product) : nullptr;
}

AUREA_JNI jstring AUREA_FN(nativeText3dProductId)(JNIEnv* env, jclass) {
    return utf_string(env, hyper::text3d_product_id());
}

AUREA_JNI jstring AUREA_FN(nativeHyperSubscriptionId)(JNIEnv* env, jclass) {
    return utf_string(env, hyper::kHyperSubscriptionId);
}

AUREA_JNI jobjectArray AUREA_FN(nativeSubscriptionProductIds)(JNIEnv* env, jclass) {
    const auto ids = hyper::subscription_product_ids();
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(ids.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(ids.size()); ++i) {
        jstring s = utf_string(env, ids[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

/// 1.0.9: os planos do AureaHyper à venda, na ordem da tela (semanal, mensal, anual).
AUREA_JNI jobjectArray AUREA_FN(nativeHyperPlansOnSale)(JNIEnv* env, jclass) {
    const auto ids = hyper::hyper_plans_on_sale();
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(ids.size()), stringClass, nullptr);
    if (!out) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(ids.size()); ++i) {
        jstring s = utf_string(env, ids[static_cast<usize>(i)].c_str());
        env->SetObjectArrayElement(out, i, s);
        env->DeleteLocalRef(s);
    }
    return out;
}

/// 1.0.9: o selo "economize N%" do anual (preços da loja em micros; 0 = sem selo).
AUREA_JNI jint AUREA_FN(nativeHyperAnnualSavingsPercent)(JNIEnv*, jclass, jlong weekly, jlong monthly, jlong annual) {
    return static_cast<jint>(hyper::hyper_annual_savings_percent(weekly, monthly, annual));
}

/// `itemProduct` null = item só do AureaHyper (as 3 ferramentas Hyper).
AUREA_JNI jboolean AUREA_FN(nativeHasPaidAccess)(JNIEnv* env, jclass, jobjectArray owned, jstring itemProduct) {
    const std::vector<std::string> products = jni_string_list(env, owned);
    if (!itemProduct) return hyper::has_access(products, nullptr) ? JNI_TRUE : JNI_FALSE;
    const std::string item = to_string(env, itemProduct);
    return hyper::has_access(products, item.c_str()) ? JNI_TRUE : JNI_FALSE;
}

/// A pasta dos modelos sob demanda (GFPGAN; hyper/HyperNeural.hpp).
AUREA_JNI void AUREA_FN(nativeHyperSetModelDirectory)(JNIEnv* env, jclass, jstring path) {
    hyper::set_model_directory(to_string(env, path));
}

/// [detector de rostos registrado, modelo de rostos (gfpgan-v1.4) presente e conferido].
AUREA_JNI jbooleanArray AUREA_FN(nativeHyperFaceStatus)(JNIEnv* env, jclass) {
    const jboolean v[2]{static_cast<jboolean>(hyper::face_detector_available() ? JNI_TRUE : JNI_FALSE),
                        static_cast<jboolean>(hyper::ondemand_model_ready("gfpgan-v1.4") ? JNI_TRUE : JNI_FALSE)};
    jbooleanArray out = env->NewBooleanArray(2);
    if (out) env->SetBooleanArrayRegion(out, 0, 2, v);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeExportProgress)(JNIEnv* env, jclass, jlong handle, jobject out) {
    NativeContext* c = ctx_of(handle);
    auto* pod = pod_buffer<bridge::ExportProgressPOD>(env, out, sizeof(bridge::ExportProgressPOD));
    if (!c || !pod) return JNI_FALSE;
    c->engine.fill_export_progress(*pod);
    return JNI_TRUE;
}

AUREA_JNI jstring AUREA_FN(nativeExportDiagnostics)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    const std::string report = c ? c->engine.export_diagnostics() : "{}";
    return utf_string(env, report.c_str());
}

AUREA_JNI jint AUREA_FN(nativeLocalAiStatus)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.local_ai_status()) : 0;
}

AUREA_JNI jint AUREA_FN(nativePreviewBufferRanges)(JNIEnv* env, jclass, jlong handle, jlongArray out) {
    NativeContext* c = ctx_of(handle);
    if (!c || !out) return 0;
    const auto capacity = static_cast<u32>(std::min<jsize>(aurea::kPreviewCacheMaxFrames, env->GetArrayLength(out) / 2));
    i64 ranges[aurea::kPreviewCacheMaxFrames * 2]{};
    const u32 count = c->engine.copy_preview_buffer_ranges(ranges, capacity);
    jlong encoded[aurea::kPreviewCacheMaxFrames * 2]{};
    for (u32 i = 0; i < count * 2; ++i) encoded[i] = static_cast<jlong>(ranges[i]);
    if (count) env->SetLongArrayRegion(out, 0, static_cast<jsize>(count * 2), encoded);
    return static_cast<jint>(count);
}

// =============================================================================
// Camada vetorial (Fase 7D). Documento e caminhos como float[] no codec de
// vector/VectorDocument.cpp; nomes dos grupos numa string (um por linha).
// =============================================================================
namespace {
jfloatArray to_float_array(JNIEnv* env, const std::vector<f32>& v) {
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(v.size()));
    if (out && !v.empty()) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(v.size()), v.data());
    return out;
}
std::vector<f32> from_float_array(JNIEnv* env, jfloatArray a) {
    std::vector<f32> v;
    if (!a) return v;
    v.resize(static_cast<usize>(env->GetArrayLength(a)));
    if (!v.empty()) env->GetFloatArrayRegion(a, 0, static_cast<jsize>(v.size()), v.data());
    return v;
}
jlong result_id(const Result<u64>& r) { return r.ok() ? static_cast<jlong>(*r) : -static_cast<jlong>(r.status().code()); }
} // namespace

AUREA_JNI jlong AUREA_FN(nativeAddVectorLayer)(JNIEnv*, jclass, jlong handle, jint preset) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    return result_id(c->engine.add_vector_layer(static_cast<u32>(std::max(0, preset))));
}

AUREA_JNI jfloatArray AUREA_FN(nativeVectorDocument)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::vector<f32> v;
    std::string names;
    if (!c || !c->engine.vector_document(static_cast<u64>(layer), v, names)) return nullptr;
    return to_float_array(env, v);
}

AUREA_JNI jstring AUREA_FN(nativeVectorGroupNames)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::vector<f32> v;
    std::string names;
    if (!c || !c->engine.vector_document(static_cast<u64>(layer), v, names)) return nullptr;
    return utf_string(env, names.c_str());
}

AUREA_JNI jboolean AUREA_FN(nativeSetVectorDocument)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray doc, jstring names, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || !doc) return JNI_FALSE;
    const std::vector<f32> v = from_float_array(env, doc);
    return c->engine.set_vector_document(static_cast<u64>(layer), v.data(), v.size(), to_string(env, names), continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

// Lote X do AE: árvore de formas (EngineVectorTree.cpp), só o painel do Aurea PC usa.
AUREA_JNI jfloatArray AUREA_FN(nativeVectorTree)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::vector<f32> v;
    std::string names;
    if (!c || !c->engine.vector_tree(static_cast<u64>(layer), v, names)) return nullptr;
    return to_float_array(env, v);
}

AUREA_JNI jstring AUREA_FN(nativeVectorTreeNames)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    std::vector<f32> v;
    std::string names;
    if (!c || !c->engine.vector_tree(static_cast<u64>(layer), v, names)) return nullptr;
    return utf_string(env, names.c_str());
}

AUREA_JNI jboolean AUREA_FN(nativeVectorTreeEdit)(JNIEnv* env, jclass, jlong handle, jlong layer, jintArray path, jint op, jint a, jint b,
                                                  jint c3, jfloatArray values, jstring name, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || op < 0 || a < 0 || b < 0 || c3 < 0) return JNI_FALSE;
    std::vector<jint> raw;
    if (path) {
        const jsize n = env->GetArrayLength(path);
        if (n > 16) return JNI_FALSE;
        raw.resize(static_cast<usize>(n));
        if (n > 0) env->GetIntArrayRegion(path, 0, n, raw.data());
    }
    std::vector<u32> where;
    where.reserve(raw.size());
    for (jint v : raw) {
        if (v < 0) return JNI_FALSE;
        where.push_back(static_cast<u32>(v));
    }
    const std::vector<f32> vals = values ? from_float_array(env, values) : std::vector<f32>{};
    const std::string label = name ? to_string(env, name) : std::string();
    return c->engine.vector_tree_edit(static_cast<u64>(layer), where.empty() ? nullptr : where.data(), static_cast<u32>(where.size()),
                                      static_cast<u32>(op), static_cast<u32>(a), static_cast<u32>(b), static_cast<u32>(c3),
                                      vals.empty() ? nullptr : vals.data(), static_cast<u32>(vals.size()),
                                      label.empty() ? nullptr : label.c_str(), continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeVectorPathAt)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint path) {
    NativeContext* c = ctx_of(handle);
    std::vector<f32> v;
    if (!c || group < 0 || path < 0 || !c->engine.vector_path_at(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path), v)) return nullptr;
    return to_float_array(env, v);
}

// Pontos do vetor 3D no palco (EngineVector3D.cpp): projetar, levar ao plano e arrastar.
AUREA_JNI jfloatArray AUREA_FN(nativeVectorPathStagePoints)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint path) {
    NativeContext* c = ctx_of(handle);
    std::vector<f32> v;
    if (!c || group < 0 || path < 0 || !c->engine.vector_path_stage_points(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path), v)) return nullptr;
    return to_float_array(env, v);
}

AUREA_JNI jfloatArray AUREA_FN(nativeVectorPathUnproject)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jfloat x, jfloat y) {
    NativeContext* c = ctx_of(handle);
    Vec2 g;
    if (!c || group < 0 || !c->engine.vector_path_unproject(static_cast<u64>(layer), static_cast<u32>(group), x, y, g)) return nullptr;
    const std::vector<f32> v{g.x, g.y};
    return to_float_array(env, v);
}

AUREA_JNI jint AUREA_FN(nativeDragVectorPathOnStage)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint path, jint kind,
                                                     jintArray points, jfloat fromX, jfloat fromY, jfloat toX, jfloat toY, jint locks, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0 || path < 0 || kind < 0 || !points) return -1;
    const jsize n = env->GetArrayLength(points);
    if (n <= 0 || n > 4096) return -1;
    std::vector<u32> idx(static_cast<usize>(n));
    env->GetIntArrayRegion(points, 0, n, reinterpret_cast<jint*>(idx.data()));
    return c->engine.drag_vector_path_on_stage(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path), static_cast<u32>(kind),
                                               idx.data(), static_cast<u32>(idx.size()), fromX, fromY, toX, toY, static_cast<u32>(locks), continuing == JNI_TRUE);
}

AUREA_JNI jboolean AUREA_FN(nativeSetVectorPath)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint path, jfloatArray bez, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0 || path < 0 || !bez) return JNI_FALSE;
    const std::vector<f32> v = from_float_array(env, bez);
    return c->engine.set_vector_path(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path), v.data(), v.size(), continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleMaskPathPointsKey)(JNIEnv* env, jclass, jlong handle, jlong layer, jint mask, jintArray points) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0 || !points) return JNI_FALSE;
    const jsize n = env->GetArrayLength(points);
    std::vector<u32> indices(static_cast<usize>(n));
    if (n > 0) env->GetIntArrayRegion(points, 0, n, reinterpret_cast<jint*>(indices.data()));
    return c->engine.toggle_mask_path_points_key(static_cast<u64>(layer), static_cast<u32>(mask), indices.data(), static_cast<u32>(n)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleVectorPathPointsKey)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint path, jintArray points) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0 || path < 0 || !points) return JNI_FALSE;
    const jsize n = env->GetArrayLength(points);
    std::vector<u32> indices(static_cast<usize>(n));
    if (n > 0) env->GetIntArrayRegion(points, 0, n, reinterpret_cast<jint*>(indices.data()));
    return c->engine.toggle_vector_path_points_key(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path), indices.data(), static_cast<u32>(n))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleVectorPathKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint path) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && path >= 0 && c->engine.ensure_vector_path_key(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeAddVectorGroup)(JNIEnv*, jclass, jlong handle, jlong layer, jint kind) {
    NativeContext* c = ctx_of(handle);
    return c && kind >= 0 ? c->engine.add_vector_group(static_cast<u64>(layer), static_cast<u32>(kind)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveVectorGroup)(JNIEnv*, jclass, jlong handle, jlong layer, jint group) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && c->engine.remove_vector_group(static_cast<u64>(layer), static_cast<u32>(group)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jint AUREA_FN(nativeAddVectorPath)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint kind, jfloatArray bez) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0 || kind < 0) return -1;
    const std::vector<f32> v = from_float_array(env, bez);
    return c->engine.add_vector_path(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(kind), v.empty() ? nullptr : v.data(), v.size());
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveVectorPath)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint path) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && path >= 0 && c->engine.remove_vector_path(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMakeVectorPathEditable)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint path) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && path >= 0 && c->engine.make_vector_path_editable(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path))
               ? JNI_TRUE : JNI_FALSE;
}

// Bugs 0.3.4 (bug 11): "Converter em contorno" (EngineOmegaOutline.cpp).
AUREA_JNI jboolean AUREA_FN(nativeConvertShapeToOutline)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.convert_shape_to_outline(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryVectorParams)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0) return nullptr;
    std::vector<f32> v(Engine::kVectorParamFloats);
    if (c->engine.query_vector_params(static_cast<u64>(layer), static_cast<u32>(group), v.data(), Engine::kVectorParamFloats) == 0) return nullptr;
    return to_float_array(env, v);
}

AUREA_JNI jboolean AUREA_FN(nativeSetVectorParam)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint param, jfloat value, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && param >= 0
                   && c->engine.set_vector_param(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(param), value, continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleVectorParamKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint param) {
    NativeContext* c = ctx_of(handle);
    // "Marcar keyframe" no painel: com keyframe no cabeçote REGRAVA o valor
    // avaliado. Apagar continua no menu do keyframe, na timeline.
    return c && group >= 0 && param >= 0 && c->engine.ensure_vector_param_key(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(param))
               ? JNI_TRUE : JNI_FALSE;
}

// Operadores de caminho do grupo (AE shape operators). Os valores vão por
// nativeSetVectorParam / nativeToggleVectorParamKey com o id do operador.
AUREA_JNI jfloatArray AUREA_FN(nativeQueryVectorModifiers)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0) return nullptr;
    std::vector<f32> v(static_cast<usize>(kVecMaxModifiers) * Engine::kVectorModifierFloats);
    const u32 n = c->engine.query_vector_modifiers(static_cast<u64>(layer), static_cast<u32>(group), v.data(), static_cast<u32>(v.size()));
    v.resize(static_cast<usize>(n) * Engine::kVectorModifierFloats);
    return to_float_array(env, v);
}

AUREA_JNI jint AUREA_FN(nativeAddVectorModifier)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint type) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && type >= 0 ? c->engine.add_vector_modifier(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(type)) : -1;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveVectorModifier)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint index) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && index >= 0 && c->engine.remove_vector_modifier(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(index))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeMoveVectorModifier)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint from, jint to) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && from >= 0 && to >= 0
                   && c->engine.move_vector_modifier(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(from), static_cast<u32>(to))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetVectorModifierEnabled)(JNIEnv*, jclass, jlong handle, jlong layer, jint group, jint index, jboolean enabled) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && index >= 0
                   && c->engine.set_vector_modifier_enabled(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(index), enabled == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryShapeParams)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<f32> v(Engine::kShapeParamFloats);
    if (c->engine.query_shape_params(static_cast<u64>(layer), v.data(), Engine::kShapeParamFloats) == 0) return nullptr;
    return to_float_array(env, v);
}

AUREA_JNI jboolean AUREA_FN(nativeSetShapeParamAnim)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat value, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && param >= 0 && c->engine.set_shape_param(static_cast<u64>(layer), static_cast<u32>(param), value, continuing == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleShapeParamKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint param) {
    NativeContext* c = ctx_of(handle);
    // The inspector diamond removes the key when it already exists here.
    return c && param >= 0 && c->engine.toggle_shape_param_key(static_cast<u64>(layer), static_cast<u32>(param)) ? JNI_TRUE : JNI_FALSE;
}

// =============================================================================
// Omega aparência (área 05): Borda e sombra, Cor e preenchimento, ímã e código
// de cor — EngineOmegaAppearance.cpp, core/SnapMath.hpp, core/ColorCode.hpp.
// =============================================================================
AUREA_JNI jint AUREA_FN(nativeDecorationAdd)(JNIEnv*, jclass, jlong handle, jlong layer, jint role) {
    NativeContext* c = ctx_of(handle);
    if (!c || role < 0) return -1;
    const u32 id = c->engine.decoration_add(static_cast<u64>(layer), static_cast<u32>(role));
    return id == kInvalidIndex ? -1 : static_cast<jint>(id);
}

AUREA_JNI jboolean AUREA_FN(nativeDecorationMove)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId, jint slot) {
    NativeContext* c = ctx_of(handle);
    return c && effectId >= 0 && slot >= 0
        && c->engine.decoration_move(static_cast<u64>(layer), static_cast<u32>(effectId), static_cast<u32>(slot)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeDecorationSetShadowOffset)(JNIEnv*, jclass, jlong handle, jlong layer, jint effectId, jfloat dx, jfloat dy) {
    NativeContext* c = ctx_of(handle);
    return c && effectId >= 0
        && c->engine.decoration_set_shadow_offset(static_cast<u64>(layer), static_cast<u32>(effectId), dx, dy) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeDecorationShadowOffset)(JNIEnv* env, jclass, jlong handle, jlong layer, jint effectId) {
    NativeContext* c = ctx_of(handle);
    f32 dx = 0.0f, dy = 0.0f;
    if (!c || effectId < 0 || !c->engine.decoration_shadow_offset(static_cast<u64>(layer), static_cast<u32>(effectId), dx, dy)) return nullptr;
    return to_float_array(env, std::vector<f32>{dx, dy});
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryShapeFill)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    std::vector<f32> v(Engine::kShapeFillFloats);
    if (c->engine.query_shape_fill(static_cast<u64>(layer), v.data(), Engine::kShapeFillFloats) == 0) return nullptr;
    return to_float_array(env, v);
}

AUREA_JNI jboolean AUREA_FN(nativeSetShapeFillMode)(JNIEnv*, jclass, jlong handle, jlong layer, jint mode) {
    NativeContext* c = ctx_of(handle);
    return c && mode >= 0 && c->engine.set_shape_fill_mode(static_cast<u64>(layer), static_cast<u32>(mode)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetShapeGradientType)(JNIEnv*, jclass, jlong handle, jlong layer, jint type) {
    NativeContext* c = ctx_of(handle);
    return c && type >= 0 && c->engine.set_shape_gradient_type(static_cast<u64>(layer), static_cast<u32>(type)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetShapeFillValue)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jfloatArray values) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0) return JNI_FALSE;
    const std::vector<f32> v = from_float_array(env, values);
    return c->engine.set_shape_fill_value(static_cast<u64>(layer), static_cast<u32>(group), v.data(), static_cast<u32>(v.size()))
               ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeToggleShapeFillKey)(JNIEnv*, jclass, jlong handle, jlong layer, jint group) {
    NativeContext* c = ctx_of(handle);
    return c && group >= 0 && c->engine.toggle_shape_fill_key(static_cast<u64>(layer), static_cast<u32>(group)) ? JNI_TRUE : JNI_FALSE;
}

/// Alvos do ímã intercalados: [valor0, guia0, valor1, guia1, …].
AUREA_JNI jfloatArray AUREA_FN(nativeQuerySnapTargets)(JNIEnv* env, jclass, jlong handle, jlong layer, jint axis) {
    NativeContext* c = ctx_of(handle);
    if (!c || axis < 0) return nullptr;
    constexpr u32 kCap = 512;
    std::vector<f32> values(kCap), guides(kCap);
    const u32 n = c->engine.query_snap_targets(static_cast<u64>(layer), static_cast<u32>(axis), values.data(), guides.data(), kCap);
    std::vector<f32> out(static_cast<usize>(n) * 2);
    for (u32 i = 0; i < n; ++i) { out[i * 2] = values[i]; out[i * 2 + 1] = guides[i]; }
    return to_float_array(env, out);
}

// Contas puras (sem motor): as duas interfaces usam o mesmo número.
AUREA_JNI jfloatArray AUREA_FN(snapValueFromFinger)(JNIEnv* env, jclass, jfloatArray targets, jfloat plateau, jfloat finger) {
    const std::vector<f32> t = from_float_array(env, targets);
    i32 active = -1;
    const f32 v = snap::value_from_finger(t.data(), static_cast<u32>(t.size()), plateau, finger, &active);
    return to_float_array(env, std::vector<f32>{v, static_cast<f32>(active)});
}

AUREA_JNI jfloat AUREA_FN(snapFingerFromValue)(JNIEnv* env, jclass, jfloatArray targets, jfloat plateau, jfloat value) {
    const std::vector<f32> t = from_float_array(env, targets);
    return snap::finger_from_value(t.data(), static_cast<u32>(t.size()), plateau, value);
}

AUREA_JNI jfloatArray AUREA_FN(dialSnap)(JNIEnv* env, jclass, jfloat accumDeg) {
    bool snapped = false;
    const f32 v = snap::dial_snap(accumDeg, &snapped);
    return to_float_array(env, std::vector<f32>{v, snapped ? 1.0f : 0.0f});
}

AUREA_JNI jfloatArray AUREA_FN(hueSnap)(JNIEnv* env, jclass, jfloat hueDeg) {
    bool snapped = false;
    const f32 v = snap::hue_snap(hueDeg, &snapped);
    return to_float_array(env, std::vector<f32>{v, snapped ? 1.0f : 0.0f});
}

AUREA_JNI jfloat AUREA_FN(hueTouchStart)(JNIEnv*, jclass, jfloat currentDeg, jfloat touchDeg) {
    return snap::hue_touch_start(currentDeg, touchDeg);
}

AUREA_JNI jfloat AUREA_FN(padAcceleration)(JNIEnv*, jclass, jfloat smoothedSpeed) {
    return snap::pad_acceleration(smoothedSpeed);
}

AUREA_JNI jint AUREA_FN(nudgeSide)(JNIEnv*, jclass, jfloat x, jfloat y, jfloat width, jfloat height) {
    return static_cast<jint>(snap::nudge_side(x, y, width, height));
}

AUREA_JNI jfloatArray AUREA_FN(parseColorCode)(JNIEnv* env, jclass, jstring text) {
    if (!text) return nullptr;
    const char* chars = utf_chars(env, text);
    if (!chars) return nullptr;
    f32 rgba[4]{};
    const bool ok = color_code::parse(std::string_view(chars), rgba);
    utf_release(env, text, chars);
    return ok ? to_float_array(env, std::vector<f32>{rgba[0], rgba[1], rgba[2], rgba[3]}) : nullptr;
}

AUREA_JNI jstring AUREA_FN(formatColorCode)(JNIEnv* env, jclass, jfloat r, jfloat g, jfloat b, jfloat a, jboolean withAlpha) {
    const f32 rgba[4] = {r, g, b, a};
    char text[16]{};
    (void)color_code::format(rgba, withAlpha == JNI_TRUE, text, sizeof(text));
    return utf_string(env, text);
}

AUREA_JNI jboolean AUREA_FN(colorWantsDarkText)(JNIEnv*, jclass, jfloat r, jfloat g, jfloat b, jfloat a) {
    const f32 rgba[4] = {r, g, b, a};
    return color_code::wants_dark_text(rgba) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeAddFreehandPath)(JNIEnv* env, jclass, jlong handle, jlong layer, jfloatArray xy, jfloat error) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const std::vector<f32> v = from_float_array(env, xy);
    return result_id(c->engine.add_freehand_path(static_cast<u64>(layer), v.data(), v.size(), error));
}

// --- Omega conteúdo (área 06) ----------------------------------------------------
AUREA_JNI jlong AUREA_FN(nativeAddDrawingLayer)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    return result_id(c->engine.add_drawing_layer());
}

/// Traço do editor de desenho: x, y (px da composição) e pressão intercalados.
AUREA_JNI jlong AUREA_FN(nativeAddDrawingStroke)(JNIEnv* env, jclass, jlong handle, jlong layer, jint tool, jfloatArray rgba, jfloat width, jfloatArray xyp) {
    NativeContext* c = ctx_of(handle);
    if (!c || !xyp || tool < 0) return -static_cast<jlong>(Errc::InvalidArgument);
    const std::vector<f32> color = from_float_array(env, rgba);
    const std::vector<f32> v = from_float_array(env, xyp);
    return result_id(c->engine.add_drawing_stroke(static_cast<u64>(layer), static_cast<u32>(tool), color.size() >= 4 ? color.data() : nullptr,
                                                  width, v.data(), v.size()));
}

AUREA_JNI jint AUREA_FN(nativeVectorLayerFlags)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.vector_layer_flags(static_cast<u64>(layer))) : 0;
}

AUREA_JNI jint AUREA_FN(nativeEditVectorPath)(JNIEnv* env, jclass, jlong handle, jlong layer, jint group, jint path, jint op, jfloatArray args, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || group < 0 || path < 0 || op < 0) return -1;
    const std::vector<f32> v = from_float_array(env, args);
    return c->engine.edit_vector_path(static_cast<u64>(layer), static_cast<u32>(group), static_cast<u32>(path), static_cast<Engine::PathOp>(op),
                                      v.empty() ? nullptr : v.data(), static_cast<u32>(v.size()), continuing == JNI_TRUE);
}

AUREA_JNI jint AUREA_FN(nativeEditMaskPath)(JNIEnv* env, jclass, jlong handle, jlong layer, jint mask, jint op, jfloatArray args, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    if (!c || mask < 0 || op < 0) return -1;
    const std::vector<f32> v = from_float_array(env, args);
    return c->engine.edit_mask_path(static_cast<u64>(layer), static_cast<u32>(mask), static_cast<Engine::PathOp>(op),
                                    v.empty() ? nullptr : v.data(), static_cast<u32>(v.size()), continuing == JNI_TRUE);
}

AUREA_JNI jboolean AUREA_FN(nativeDragTextBoxWidth)(JNIEnv*, jclass, jlong handle, jlong layer, jfloat dx, jfloat dy, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.drag_text_box_width(static_cast<u64>(layer), dx, dy, continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jfloatArray AUREA_FN(nativeQueryShapeParamHandles)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    if (!c) return nullptr;
    f32 v[shape::kMaxParamHandles * Engine::kShapeHandleFloats];
    const u32 n = c->engine.query_shape_param_handles(static_cast<u64>(layer), v, shape::kMaxParamHandles * Engine::kShapeHandleFloats);
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(n * Engine::kShapeHandleFloats));
    if (out && n) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(n * Engine::kShapeHandleFloats), v);
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeDragShapeParamHandle)(JNIEnv*, jclass, jlong handle, jlong layer, jint param, jfloat x, jfloat y, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && param >= 0 && c->engine.drag_shape_param_handle(static_cast<u64>(layer), static_cast<u32>(param), x, y, continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeResizeShapeHandle)(JNIEnv*, jclass, jlong handle, jlong layer, jint which, jfloat du, jfloat dv,
                                                     jboolean keepRatio, jboolean fromCenter, jboolean continuing) {
    NativeContext* c = ctx_of(handle);
    return c && which >= 0 && c->engine.resize_shape_handle(static_cast<u64>(layer), static_cast<u32>(which), du, dv, keepRatio == JNI_TRUE,
                                                             fromCenter == JNI_TRUE, continuing == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeRemoveImportedFont)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c || !path) return JNI_FALSE;
    return c->engine.remove_imported_font(to_string(env, path)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jlong AUREA_FN(nativeImportSvg)(JNIEnv* env, jclass, jlong handle, jbyteArray bytes, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c || !bytes) return -static_cast<jlong>(Errc::InvalidArgument);
    std::string text(static_cast<usize>(env->GetArrayLength(bytes)), '\0');
    if (!text.empty()) env->GetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()), reinterpret_cast<jbyte*>(text.data()));
    const std::string n = to_string(env, name);
    return result_id(c->engine.import_svg(text, n.c_str()));
}

AUREA_JNI jlong AUREA_FN(nativeImportPsd)(JNIEnv* env, jclass, jlong handle, jstring path, jstring name) {
    NativeContext* c=ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto p=to_string(env,path), n=to_string(env,name);
    return result_id(c->engine.import_psd(p,n.c_str()));
}

/// GIF animado (0.2.7): pré-composição com os quadros, em loop.
AUREA_JNI jlong AUREA_FN(nativeImportGif)(JNIEnv* env, jclass, jlong handle, jstring path, jstring name) {
    NativeContext* c=ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto p=to_string(env,path), n=to_string(env,name);
    return result_id(c->engine.import_gif(p,n.c_str()));
}

#if defined(__ANDROID__)
// --- 1.2.5 WebP animado (Android 12+: AImageDecoder do sistema) ---------------
// O NDK só tem a animação a partir da API 31 e o app roda desde a 26: as funções
// vêm por dlsym (no aparelho antigo o WebP entra como imagem parada, como antes).
namespace {
struct AnimDecoderApi {
    int (*createFromFd)(int, AImageDecoder**) = nullptr;
    void (*destroy)(AImageDecoder*) = nullptr;
    const AImageDecoderHeaderInfo* (*header)(const AImageDecoder*) = nullptr;
    int32_t (*width)(const AImageDecoderHeaderInfo*) = nullptr;
    int32_t (*height)(const AImageDecoderHeaderInfo*) = nullptr;
    int (*setFormat)(AImageDecoder*, int32_t) = nullptr;
    int (*setUnpremul)(AImageDecoder*, bool) = nullptr;
    size_t (*stride)(AImageDecoder*) = nullptr;
    int (*decode)(AImageDecoder*, void*, size_t, size_t) = nullptr;
    bool (*isAnimated)(AImageDecoder*) = nullptr;
    int (*advance)(AImageDecoder*) = nullptr;
    AImageDecoderFrameInfo* (*infoCreate)() = nullptr;
    void (*infoDelete)(AImageDecoderFrameInfo*) = nullptr;
    int (*frameInfo)(AImageDecoder*, AImageDecoderFrameInfo*) = nullptr;
    int64_t (*duration)(const AImageDecoderFrameInfo*) = nullptr;
    bool ok = false;
};

const AnimDecoderApi& anim_decoder_api() {
    static const AnimDecoderApi api = [] {
        AnimDecoderApi a;
        void* lib = ::dlopen("libjnigraphics.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return a;
        const auto get = [lib](auto& fn, const char* symbol) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(::dlsym(lib, symbol)); return fn != nullptr; };
        a.ok = get(a.createFromFd, "AImageDecoder_createFromFd") && get(a.destroy, "AImageDecoder_delete")
            && get(a.header, "AImageDecoder_getHeaderInfo") && get(a.width, "AImageDecoderHeaderInfo_getWidth")
            && get(a.height, "AImageDecoderHeaderInfo_getHeight") && get(a.setFormat, "AImageDecoder_setAndroidBitmapFormat")
            && get(a.setUnpremul, "AImageDecoder_setUnpremultipliedRequired") && get(a.stride, "AImageDecoder_getMinimumStride")
            && get(a.decode, "AImageDecoder_decodeImage") && get(a.isAnimated, "AImageDecoder_isAnimated")
            && get(a.advance, "AImageDecoder_advanceFrame") && get(a.infoCreate, "AImageDecoderFrameInfo_create")
            && get(a.infoDelete, "AImageDecoderFrameInfo_delete") && get(a.frameInfo, "AImageDecoder_getFrameInfo")
            && get(a.duration, "AImageDecoderFrameInfo_getDuration");
        return a;
    }();
    return api;
}
} // namespace
#endif

/// Imagem animada (WebP) pelo decodificador do sistema → a pré-composição em loop
/// do GIF (Engine::import_animated_frames). Id da camada; −código. −NotSupported =
/// não é animada (ou o Android não anima): a casca importa como imagem comum.
AUREA_JNI jlong AUREA_FN(nativeImportAnimatedImage)(JNIEnv* env, jclass, jlong handle, jstring path, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
#if !defined(__ANDROID__)
    // Aurea PC: sem o decodificador do Android; a casca importa como imagem comum.
    (void)env; (void)path; (void)name;
    return -static_cast<jlong>(Errc::NotSupported);
#else
    const AnimDecoderApi& api = anim_decoder_api();
    if (!api.ok) return -static_cast<jlong>(Errc::NotSupported);
    const std::string p = to_string(env, path), n = to_string(env, name);
    const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -static_cast<jlong>(Errc::IoError);
    AImageDecoder* dec = nullptr;
    struct Closer {
        const AnimDecoderApi& api; int fd; AImageDecoder*& dec; AImageDecoderFrameInfo* info = nullptr;
        ~Closer() { if (info) api.infoDelete(info); if (dec) api.destroy(dec); ::close(fd); }
    } closer{api, fd, dec};
    if (api.createFromFd(fd, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec) return -static_cast<jlong>(Errc::UnsupportedFormat);
    if (!api.isAnimated(dec)) return -static_cast<jlong>(Errc::NotSupported);
    const AImageDecoderHeaderInfo* info = api.header(dec);
    const i32 w = api.width(info), h = api.height(info);
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return -static_cast<jlong>(Errc::BudgetExceeded);
    (void)api.setFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888);
    (void)api.setUnpremul(dec, true);   // o motor guarda alfa reto
    const size_t stride = api.stride(dec);
    const size_t rowBytes = static_cast<size_t>(w) * 4;
    if (stride < rowBytes) return -static_cast<jlong>(Errc::UnsupportedFormat);
    std::vector<u8> canvas(stride * static_cast<size_t>(h), 0);
    std::vector<u8> frames;
    std::vector<i32> durations;
    closer.info = api.infoCreate();
    constexpr u32 kMaxFrames = 600;
    const u64 frameBytes = static_cast<u64>(rowBytes) * static_cast<u64>(h);
    for (u32 i = 0; i < kMaxFrames; ++i) {
        // O mesmo buffer em todos: o sistema mistura o quadro novo com o anterior.
        if (api.decode(dec, canvas.data(), stride, canvas.size()) != ANDROID_IMAGE_DECODER_SUCCESS) break;
        if (frameBytes * (i + 1) > (512ull << 20)) return -static_cast<jlong>(Errc::BudgetExceeded);
        for (i32 y = 0; y < h; ++y)
            frames.insert(frames.end(), canvas.begin() + static_cast<std::ptrdiff_t>(stride * y),
                          canvas.begin() + static_cast<std::ptrdiff_t>(stride * y + rowBytes));
        i64 ns = 100'000'000;
        if (closer.info && api.frameInfo(dec, closer.info) == ANDROID_IMAGE_DECODER_SUCCESS) ns = api.duration(closer.info);
        durations.push_back(static_cast<i32>(std::clamp<i64>(ns / 1'000'000, 0, 60'000)));
        if (api.advance(dec) != ANDROID_IMAGE_DECODER_SUCCESS) break;
    }
    if (durations.empty()) return -static_cast<jlong>(Errc::DecodeFailed);
    return result_id(c->engine.import_animated_frames(p, n.c_str(), static_cast<u32>(w), static_cast<u32>(h),
                                                     static_cast<u32>(durations.size()), frames.data(), durations.data()));
#endif
}

AUREA_JNI jstring AUREA_FN(nativeForegroundModelDirectory)(JNIEnv* env,jclass,jlong handle) {
    auto* c=ctx_of(handle);return utf_string(env, c?c->engine.foreground_model_directory().c_str():"");
}
AUREA_JNI jlong AUREA_FN(nativeCreateGrid)(JNIEnv* env,jclass,jlong handle,jlongArray ids) {
    auto* c=ctx_of(handle);if(!c||!ids)return -1;
    const auto n=env->GetArrayLength(ids);if(n<1||n>512)return -1;
    std::vector<jlong> values(n);env->GetLongArrayRegion(ids,0,n,values.data());
    std::vector<u64> selected(values.begin(),values.end());return result_id(c->engine.create_grid(selected.data(),static_cast<u32>(n)));
}
// Omega grid (0.3.5): a grade "controlada por" um nulo.
AUREA_JNI jboolean AUREA_FN(nativeIsGridController)(JNIEnv*, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.is_grid_controller(static_cast<u64>(layer)) ? JNI_TRUE : JNI_FALSE;
}
AUREA_JNI jlong AUREA_FN(nativeGridControlNull)(JNIEnv*, jclass, jlong handle, jlong grid) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jlong>(c->engine.grid_control_null(static_cast<u64>(grid))) : 0;
}
AUREA_JNI jint AUREA_FN(nativeSetGridControlNull)(JNIEnv*, jclass, jlong handle, jlong grid, jlong nullId) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.set_grid_control_null(static_cast<u64>(grid), static_cast<u64>(nullId))) : 4;
}
AUREA_JNI jlong AUREA_FN(nativeCreateGridControlNull)(JNIEnv* env, jclass, jlong handle, jlong grid, jstring name) {
    NativeContext* c = ctx_of(handle);
    if (!c) return -static_cast<jlong>(Errc::InvalidState);
    const auto n = to_string(env, name);
    return result_id(c->engine.create_grid_control_null(static_cast<u64>(grid), n.c_str()));
}

AUREA_JNI jboolean AUREA_FN(nativeSetTextPath)(JNIEnv*, jclass, jlong handle, jlong layer, jlong pathLayer, jfloat offset, jboolean perpendicular, jboolean reverse) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_text_path(static_cast<u64>(layer), static_cast<u64>(pathLayer), offset, perpendicular == JNI_TRUE, reverse == JNI_TRUE)
               ? JNI_TRUE : JNI_FALSE;
}

/// Texto no caminho completo (0.2.7): `mask` < 0 = nenhuma máscara.
AUREA_JNI jboolean AUREA_FN(nativeSetTextPathOptions)(JNIEnv*, jclass, jlong handle, jlong layer, jlong pathLayer, jint mask,
                                                      jfloat firstMargin, jfloat lastMargin, jboolean perpendicular,
                                                      jboolean reverse, jboolean forceAlign) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    Engine::TextPathOptions o;
    o.pathLayer = static_cast<u64>(pathLayer);
    o.mask = mask < 0 ? kInvalidIndex : static_cast<u32>(mask);
    o.firstMargin = firstMargin;
    o.lastMargin = lastMargin;
    o.perpendicular = perpendicular == JNI_TRUE;
    o.reverse = reverse == JNI_TRUE;
    o.forceAlign = forceAlign == JNI_TRUE;
    return c->engine.set_text_path_options(static_cast<u64>(layer), o) ? JNI_TRUE : JNI_FALSE;
}

/// Texto no caminho: [camada-guia, margem inicial (bits do float), perpendicular,
/// invertido, máscara (-1 = nenhuma), margem final (bits), forçar alinhamento].
AUREA_JNI jlongArray AUREA_FN(nativeQueryTextPath)(JNIEnv* env, jclass, jlong handle, jlong layer) {
    NativeContext* c = ctx_of(handle);
    Engine::TextPathOptions o;
    if (!c || !c->engine.query_text_path_options(static_cast<u64>(layer), o)) return nullptr;
    u32 firstBits = 0, lastBits = 0;
    std::memcpy(&firstBits, &o.firstMargin, 4);
    std::memcpy(&lastBits, &o.lastMargin, 4);
    const jlong v[7] = {static_cast<jlong>(o.pathLayer), static_cast<jlong>(firstBits), o.perpendicular ? 1 : 0, o.reverse ? 1 : 0,
                        o.mask == kInvalidIndex ? -1 : static_cast<jlong>(o.mask), static_cast<jlong>(lastBits), o.forceAlign ? 1 : 0};
    jlongArray out = env->NewLongArray(7);
    if (out) env->SetLongArrayRegion(out, 0, 7, v);
    return out;
}

AUREA_JNI jfloatArray AUREA_FN(nativeSceneSettings)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle); if (!c) return nullptr;
    float post[6]{}, floor[8]{}, fog[6]{};
    c->engine.query_scene3d_post(post); c->engine.query_scene_floor(floor); c->engine.query_scene3d_fog(fog);
    // [8] (0.4.1): 1 = o chão é o "Reflective Floor".
    // [9..14] (0.4.6): neblina volumétrica {ligada, densidade, raios, r, g, b}.
    float ao[3]{}; c->engine.query_scene3d_ao(ao);
    // [18..19] (0.5.2): chão molhado {molhado 0..1, tamanho das poças px}.
    float wet[2]{0.f, 260.f}; c->engine.query_scene_floor_wetness(wet);
    // [20..26] (1.2.0, relatório #22): o chão {r, g, b, rugosidade, refletividade, contato, fade}.
    // [27..28] (1.2.0 F2): traçado de raios {modo 0/1/2, força do GI 0..2}.
    float rt[2]{0.f, 1.f}; c->engine.query_scene3d_raytracing(rt);
    // [29..30]: ambiente pronto que a cena segue (-1 = nenhum) e tipo de chão (0..4).
    float values[31]{static_cast<float>(c->engine.studio_environment()), floor[0], post[0], post[1], post[2], post[3], post[4], post[5],
                     aurea::Engine::is_reflective_floor(floor) ? 1.f : 0.f, fog[0], fog[1], fog[2], fog[3], fog[4], fog[5], ao[0], ao[1], ao[2],
                     wet[0], wet[1], floor[1], floor[2], floor[3], floor[4], floor[5], floor[6], floor[7], rt[0], rt[1],
                     static_cast<float>(c->engine.scene3d_mood()), static_cast<float>(c->engine.scene_floor_look())};
    auto out = env->NewFloatArray(31); if (out) env->SetFloatArrayRegion(out, 0, 31, values); return out;
}
AUREA_JNI jfloatArray AUREA_FN(nativeScene3dVfxSettings)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle);
    float values[4]{};
    if (!c || !c->engine.query_scene3d_vfx(values)) return nullptr;
    auto out = env->NewFloatArray(4);
    if (out) env->SetFloatArrayRegion(out, 0, 4, values);
    return out;
}
AUREA_JNI jboolean AUREA_FN(nativeSetScene3dVfxSetting)(JNIEnv*, jclass, jlong handle, jint parameter, jfloat value) {
    auto* c = ctx_of(handle);
    return c && parameter >= 0 && c->engine.set_scene3d_vfx_setting(static_cast<u32>(parameter), value);
}
AUREA_JNI jboolean AUREA_FN(nativeSetSceneSetting)(JNIEnv*, jclass, jlong handle, jint parameter, jfloat value) {
    auto* c = ctx_of(handle); if (!c || !std::isfinite(value)) return false;
    auto& e = c->engine;
    float post[6]{}, floor[8]{}, fog[6]{};
    e.query_scene3d_post(post); e.query_scene_floor(floor); e.query_scene3d_fog(fog);
    switch (parameter) {
    case 0: {
        // Fonte de luz (0.3.1): só a luz. Antes este caso regravava o chão com
        // um cinza fixo (.18, rugosidade .2) e o 0 apagava o chão — a cor, o
        // reflexo, a sombra e o "Só sombra" do usuário se perdiam a cada toque.
        // Agora o chão não é tocado: ele tem os próprios chips (caso 1), e
        // acendê-lo aqui seria uma 2ª mutação = um 2º passo de desfazer (a ponte
        // não abre grupo; o grupo do gesto só vale pela fila de comandos).
        // Estúdio > 0: o motor já tira o HDRI importado. Neutro (0): o HDRI sai
        // aqui (o HDRI vence o estúdio no render). Mutação sem efeito fica fora.
        const auto preset = static_cast<aurea::u32>(std::max(0.f, value));
        if (preset > 0) return e.set_studio_environment(preset).ok();
        float environment[3]{};
        const bool hdri = e.query_environment(environment) && environment[0] > .5f;
        bool ok = true;
        if (e.studio_environment() != 0) ok = e.set_studio_environment(0).ok();
        if (hdri) ok = e.clear_hdri() && ok;
        return ok;
    }
    // Chão: 0 sem chão, 1 chão visível, 2 só sombra (shadow catcher). Saindo do
    // "Reflective Floor" o motor volta ao chão padrão (Engine::set_scene_floor_mode).
    case 1: return e.set_scene_floor_mode(value >= 1.5f ? 2u : value > 0 ? 1u : 0u);
    case 2: return e.set_scene3d_quality(static_cast<aurea::u32>(value));
    case 3: return e.set_scene3d_tonemap(static_cast<aurea::u32>(value), post[2]);
    case 4: return e.set_scene3d_tonemap(static_cast<aurea::u32>(post[1]), value);
    case 5: return e.set_scene3d_bloom(value > 0, post[4], post[5]);
    case 6: return e.set_scene3d_bloom(post[3] > 0, value, post[5]);
    // Limiar do bloom (mantém ligado/força atuais).
    case 7: return e.set_scene3d_bloom(post[3] > 0, post[4], value);
    // 0.4.1: o "Reflective Floor" num toque (Engine::apply_reflective_floor).
    case 8: return e.apply_reflective_floor();
    // 0.4.6: neblina volumétrica — ligar (9), densidade (10), raios (11).
    // Ligar sem densidade começa com uma névoa leve visível.
    case 9: return e.set_scene3d_fog(value > 0, value > 0 && fog[1] <= 0 ? 0.0006f : fog[1], fog[2], fog[3], fog[4], fog[5]);
    case 10: return e.set_scene3d_fog(fog[0] > 0, value, fog[2], fog[3], fog[4], fog[5]);
    case 11: return e.set_scene3d_fog(fog[0] > 0, fog[1], value, fog[3], fog[4], fog[5]);
    // 0.4.6: reflexos de tela (12) e oclusão ambiente (13) — ligados por padrão.
    case 12: e.renderer().scene_renderer().set_screen_reflections(value > 0); return true;
    case 13: case 14: case 15: {
        float ao[3]{}; e.query_scene3d_ao(ao);
        return e.set_scene3d_ao(parameter == 13 ? value > 0 : ao[0] > 0, parameter == 14 ? value : ao[1], parameter == 15 ? value : ao[2]);
    }
    // 0.5.2: chão molhado — molhado 0..1 (16) e tamanho das poças em px (17).
    case 16: case 17: {
        float wet[2]{0.f, 260.f}; e.query_scene_floor_wetness(wet);
        return e.set_scene_floor_wetness(parameter == 16 ? value : wet[0], parameter == 17 ? value : wet[1]);
    }
    // 1.2.0 (relatório #22): chão e neblina componente a componente (Engine::set_scene_environment_component).
    case 18: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27:
        return e.set_scene_environment_component(static_cast<aurea::u32>(parameter - 18), value);
    // 1.2.0 F2: traçado de raios — modo (28: 0 desligado, 1 Médio, 2 Alto) e força do GI (29).
    case 28: case 29: {
        float rt[2]{0.f, 1.f}; e.query_scene3d_raytracing(rt);
        const auto mode = static_cast<aurea::u32>(std::clamp(parameter == 28 ? value : rt[0], 0.f, 2.f) + 0.5f);
        return e.set_scene3d_raytracing(mode, parameter == 29 ? value : rt[1]);
    }
    // Painel Ambiente 3D: ambiente pronto (30) e tipo de chão (31).
    case 30: return value >= 0 && e.apply_scene3d_mood(static_cast<aurea::u32>(value));
    case 31: return value >= 0 && e.set_scene_floor_look(static_cast<aurea::u32>(value));
    default: return false;
    }
}

// =============================================================================
// Plugins de efeito (docs/plugins/README.md). A regra mora no motor
// (plugins/PluginManager.hpp); aqui só se traduz o texto.
// =============================================================================
namespace {
/// UTF-8 → jstring pela UTF-16: mensagens do glslang e nomes de arquivo podem
/// ter caracteres que o "UTF-8 modificado" do NewStringUTF recusa (emoji).
jstring utf8_jstring(JNIEnv* env, const std::string& s) {
    std::u16string out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        u32 cp = 0xFFFD;
        usize n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6 && i + 1 < s.size()) { cp = ((c & 0x1Fu) << 6) | (static_cast<u8>(s[i + 1]) & 0x3Fu); n = 2; }
        else if ((c >> 4) == 0xE && i + 2 < s.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<u8>(s[i + 2]) & 0x3Fu); n = 3;
        } else if ((c >> 3) == 0x1E && i + 3 < s.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 12)
               | ((static_cast<u8>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<u8>(s[i + 3]) & 0x3Fu); n = 4;
        }
        i += n;
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            cp -= 0x10000;
            out += static_cast<char16_t>(0xD800 + (cp >> 10));
            out += static_cast<char16_t>(0xDC00 + (cp & 0x3FF));
        } else {
            out += static_cast<char16_t>(cp > 0xFFFF ? 0xFFFD : cp);
        }
    }
    return env->NewString(reinterpret_cast<const jchar*>(out.data()), static_cast<jsize>(out.size()));
}
} // namespace

/// "ok:<id>" ou "error:<mensagem>" (mensagem para a pessoa; erro de shader com arquivo:linha).
AUREA_JNI jstring AUREA_FN(nativeInstallPlugin)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf8_jstring(env, "error:motor indisponivel");
    const std::string file = to_string(env, path);
    const Result<std::string> installed = c->engine.install_plugin(file.c_str());
    if (installed.ok()) return utf8_jstring(env, "ok:" + *installed);
    const Status st = installed.status();
    const std::string why = st.detail().empty() ? std::string(st.message()) : std::string(st.detail());
    return utf8_jstring(env, "error:" + why);
}

/// Os plugins instalados em JSON (formato em docs/plugins/README.md, "API").
AUREA_JNI jstring AUREA_FN(nativeListPlugins)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.plugins_json() : std::string("[]"));
}

AUREA_JNI jboolean AUREA_FN(nativeRemovePlugin)(JNIEnv* env, jclass, jlong handle, jstring id) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    const std::string pluginId = to_string(env, id);
    return c->engine.remove_plugin(pluginId.c_str()) ? JNI_TRUE : JNI_FALSE;
}

/// [modo seguro ligado, ligado sozinho pelas quedas].
AUREA_JNI jbooleanArray AUREA_FN(nativePluginsSafeMode)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    const jboolean flags[2] = {static_cast<jboolean>(c && c->engine.plugins_safe_mode()), static_cast<jboolean>(c && c->engine.plugins_safe_mode_automatic())};
    jbooleanArray out = env->NewBooleanArray(2);
    if (out) env->SetBooleanArrayRegion(out, 0, 2, flags);
    return out;
}

AUREA_JNI void AUREA_FN(nativeSetPluginsSafeMode)(JNIEnv*, jclass, jlong handle, jboolean on) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_plugins_safe_mode(on == JNI_TRUE);
}

AUREA_JNI void AUREA_FN(nativeMarkPluginsHealthy)(JNIEnv*, jclass, jlong handle) {
    if (NativeContext* c = ctx_of(handle)) c->engine.mark_plugins_healthy();
}

AUREA_JNI jstring AUREA_FN(nativePluginDirectory)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.plugin_directory() : std::string());
}

// =============================================================================
// 0.3.4 plugins: painéis, scripts e APIs (src/engine/EnginePluginsV2.cpp). A
// regra (permissões, domínios, limites) mora no motor; aqui só se traduz texto
// e se liga a E/S do anfitrião (rede, área de transferência, seletor) ao
// objeto Kotlin `effects.PluginHost`, chamado na própria thread do script.
// =============================================================================
namespace {

jclass g_pluginHostClass = nullptr;
jmethodID g_pluginFetch = nullptr;
jmethodID g_pluginClipRead = nullptr;
jmethodID g_pluginClipWrite = nullptr;
jmethodID g_pluginPickFile = nullptr;

/// jstring → UTF-8 de verdade (o "UTF-8 modificado" do JNI estraga emoji).
std::string plugin_utf8(JNIEnv* env, jstring s) {
    if (!s) return {};
    const jsize n = env->GetStringLength(s);
    const jchar* chars = env->GetStringChars(s, nullptr);
    if (!chars) return {};
    std::string out;
    out.reserve(static_cast<usize>(n));
    for (jsize i = 0; i < n; ++i) {
        u32 cp = chars[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n && chars[i + 1] >= 0xDC00 && chars[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (chars[i + 1] - 0xDC00);
            ++i;
        }
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    env->ReleaseStringChars(s, chars);
    return out;
}

/// A thread do script já é da JVM (a interface chamou dela); presa por garantia.
JNIEnv* plugin_env() {
    if (!g_vm) return nullptr;
    JNIEnv* env = nullptr;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (attach_current_thread(g_vm, &env) != JNI_OK) return nullptr;
    }
    return env;
}

bool plugin_clear_exception(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}

std::string plugin_array_item(JNIEnv* env, jobjectArray a, jsize i) {
    if (!a || i >= env->GetArrayLength(a)) return {};
    auto* s = static_cast<jstring>(env->GetObjectArrayElement(a, i));
    std::string out = plugin_utf8(env, s);
    if (s) env->DeleteLocalRef(s);
    return out;
}

plugins::HostIO make_plugin_host_io() {
    plugins::HostIO io;
    io.fetch = [](const plugins::HttpRequest& req) {
        plugins::HttpResponse r;
        JNIEnv* env = plugin_env();
        if (!env || !g_pluginHostClass || !g_pluginFetch) { r.error = "rede indisponivel"; return r; }
        jobjectArray headers = env->NewObjectArray(static_cast<jsize>(req.headers.size() * 2), env->FindClass("java/lang/String"), nullptr);
        for (usize i = 0; i < req.headers.size(); ++i) {
            jstring k = utf8_jstring(env, req.headers[i].first);
            jstring v = utf8_jstring(env, req.headers[i].second);
            env->SetObjectArrayElement(headers, static_cast<jsize>(i * 2), k);
            env->SetObjectArrayElement(headers, static_cast<jsize>(i * 2 + 1), v);
            env->DeleteLocalRef(k);
            env->DeleteLocalRef(v);
        }
        jstring url = utf8_jstring(env, req.url);
        jstring method = utf8_jstring(env, req.method);
        jstring body = utf8_jstring(env, req.body);
        auto* out = static_cast<jobjectArray>(env->CallStaticObjectMethod(g_pluginHostClass, g_pluginFetch, url, method, headers, body,
                                                                          static_cast<jint>(req.timeoutMs), static_cast<jint>(req.maxBytes)));
        const bool failed = plugin_clear_exception(env);
        env->DeleteLocalRef(url);
        env->DeleteLocalRef(method);
        env->DeleteLocalRef(body);
        env->DeleteLocalRef(headers);
        if (failed || !out) { r.error = "falha na rede"; return r; }
        // [ok, status, url final, erro, cabeçalhos "k\nv\n...", corpo]
        r.ok = plugin_array_item(env, out, 0) == "1";
        r.status = std::atoi(plugin_array_item(env, out, 1).c_str());
        r.url = plugin_array_item(env, out, 2);
        r.error = plugin_array_item(env, out, 3);
        const std::string hs = plugin_array_item(env, out, 4);
        usize at = 0;
        while (at < hs.size()) {
            const usize k = hs.find('\n', at);
            if (k == std::string::npos) break;
            const usize v = hs.find('\n', k + 1);
            r.headers.emplace_back(hs.substr(at, k - at), hs.substr(k + 1, (v == std::string::npos ? hs.size() : v) - k - 1));
            if (v == std::string::npos) break;
            at = v + 1;
        }
        r.body = plugin_array_item(env, out, 5);
        env->DeleteLocalRef(out);
        return r;
    };
    io.clipboardRead = [](std::string& text) {
        JNIEnv* env = plugin_env();
        if (!env || !g_pluginHostClass || !g_pluginClipRead) return false;
        auto* s = static_cast<jstring>(env->CallStaticObjectMethod(g_pluginHostClass, g_pluginClipRead));
        if (plugin_clear_exception(env) || !s) return false;
        text = plugin_utf8(env, s);
        env->DeleteLocalRef(s);
        return true;
    };
    io.clipboardWrite = [](const std::string& text) {
        JNIEnv* env = plugin_env();
        if (!env || !g_pluginHostClass || !g_pluginClipWrite) return false;
        jstring s = utf8_jstring(env, text);
        const jboolean ok = env->CallStaticBooleanMethod(g_pluginHostClass, g_pluginClipWrite, s);
        env->DeleteLocalRef(s);
        return !plugin_clear_exception(env) && ok == JNI_TRUE;
    };
    io.pickFile = [](const std::string& pluginId, const std::vector<std::string>& types) {
        plugins::PickedFile f;
        JNIEnv* env = plugin_env();
        if (!env || !g_pluginHostClass || !g_pluginPickFile) { f.error = "seletor indisponivel"; return f; }
        jobjectArray jtypes = env->NewObjectArray(static_cast<jsize>(types.size()), env->FindClass("java/lang/String"), nullptr);
        for (usize i = 0; i < types.size(); ++i) {
            jstring t = utf8_jstring(env, types[i]);
            env->SetObjectArrayElement(jtypes, static_cast<jsize>(i), t);
            env->DeleteLocalRef(t);
        }
        jstring id = utf8_jstring(env, pluginId);
        auto* out = static_cast<jobjectArray>(env->CallStaticObjectMethod(g_pluginHostClass, g_pluginPickFile, id, jtypes));
        const bool failed = plugin_clear_exception(env);
        env->DeleteLocalRef(id);
        env->DeleteLocalRef(jtypes);
        if (failed || !out) return f;   // cancelado
        // [nome, caminho, tamanho]
        f.name = plugin_array_item(env, out, 0);
        f.path = plugin_array_item(env, out, 1);
        f.size = static_cast<u64>(std::strtoull(plugin_array_item(env, out, 2).c_str(), nullptr, 10));
        f.ok = !f.path.empty();
        env->DeleteLocalRef(out);
        return f;
    };
    return io;
}

} // namespace

AUREA_JNI jlongArray AUREA_FN(nativeReportedLayerRoute)(JNIEnv* env, jclass, jlong handle, jlong comp, jlong layer) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto route = c->engine.route_to_layer(comp, layer);
    const std::vector<jlong> ids(route.begin(), route.end());
    auto out = env->NewLongArray(static_cast<jsize>(ids.size()));
    if (out && !ids.empty()) env->SetLongArrayRegion(out, 0, static_cast<jsize>(ids.size()), ids.data());
    return out;
}

AUREA_JNI jobjectArray AUREA_FN(nativeExportSourceIssues)(JNIEnv* env, jclass, jlong handle) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto issues = c->engine.export_source_issues();
    jclass type = env->FindClass("java/lang/String");
    if (!type) return nullptr;
    auto out = env->NewObjectArray(static_cast<jsize>(issues.size() * 4), type, nullptr);
    env->DeleteLocalRef(type);
    if (!out) return nullptr;
    jsize index = 0;
    for (const auto& issue : issues) {
        for (const auto& field : {std::to_string(static_cast<i64>(issue.composition)),
             std::to_string(static_cast<i64>(issue.layer)), issue.name, std::string(issue.missing ? "1" : "0")}) {
            jstring item = utf8_jstring(env, field);
            if (!item) return nullptr;
            env->SetObjectArrayElement(out, index++, item);
            env->DeleteLocalRef(item);
        }
    }
    return out;
}

AUREA_JNI jobjectArray AUREA_FN(nativePrecompControls)(JNIEnv* env, jclass, jlong handle, jlong group) {
    auto* c = ctx_of(handle);
    if (!c) return nullptr;
    const auto rows = c->engine.precomp_controls(static_cast<u64>(group));
    jclass type = env->FindClass("java/lang/String");
    if (!type) return nullptr;
    auto out = env->NewObjectArray(static_cast<jsize>(rows.size() * 9), type, nullptr);
    env->DeleteLocalRef(type);
    if (!out) return nullptr;
    jsize index = 0;
    for (const auto& row : rows) {
        const auto& v = row.value;
        const unsigned flags = (row.exposed ? 1u : 0u) | (row.overridden ? 2u : 0u) | (row.available ? 4u : 0u);
        for (const auto& field : {std::to_string(static_cast<i64>(v.target.pack())),
             std::to_string(static_cast<u32>(v.kind)), std::to_string(flags), row.name, v.text,
             std::to_string(v.rgba.x), std::to_string(v.rgba.y), std::to_string(v.rgba.z), std::to_string(v.rgba.w)}) {
            jstring item = utf8_jstring(env, field);
            if (!item) return nullptr;
            env->SetObjectArrayElement(out, index++, item);
            env->DeleteLocalRef(item);
        }
    }
    return out;
}

AUREA_JNI jboolean AUREA_FN(nativeEditPrecompControl)(JNIEnv* env, jclass, jlong handle, jlong group, jlong target,
    jint kind, jint operation, jstring text, jfloat r, jfloat g, jfloat b, jfloat a) {
    auto* c = ctx_of(handle);
    return c && c->engine.edit_precomp_control(static_cast<u64>(group), static_cast<u64>(target),
        static_cast<u32>(kind), static_cast<u32>(operation), plugin_utf8(env, text), Vec4{r, g, b, a});
}

/// Liga rede/área de transferência/seletor do Kotlin (`effects.PluginHost`) ao motor.
AUREA_JNI jboolean AUREA_FN(nativeInstallPluginHost)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    if (!c) return JNI_FALSE;
    if (!g_pluginHostClass) {
        jclass local = env->FindClass("com/aurea/aurea/effects/PluginHost");
        if (plugin_clear_exception(env) || !local) return JNI_FALSE;
        g_pluginHostClass = static_cast<jclass>(env->NewGlobalRef(local));
        env->DeleteLocalRef(local);
        g_pluginFetch = env->GetStaticMethodID(g_pluginHostClass, "fetch",
            "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;II)[Ljava/lang/String;");
        g_pluginClipRead = env->GetStaticMethodID(g_pluginHostClass, "clipboardRead", "()Ljava/lang/String;");
        g_pluginClipWrite = env->GetStaticMethodID(g_pluginHostClass, "clipboardWrite", "(Ljava/lang/String;)Z");
        g_pluginPickFile = env->GetStaticMethodID(g_pluginHostClass, "pickFile", "(Ljava/lang/String;[Ljava/lang/String;)[Ljava/lang/String;");
        if (plugin_clear_exception(env)) return JNI_FALSE;
    }
    c->engine.set_plugin_host_io(make_plugin_host_io());
    return JNI_TRUE;
}

AUREA_JNI jstring AUREA_FN(nativeInspectPlugin)(JNIEnv* env, jclass, jlong handle, jstring path) {
    NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.inspect_plugin(plugin_utf8(env, path).c_str()) : std::string("{\"ok\":false,\"error\":\"motor\"}"));
}

// --- Criar plugin no app (1.2.5, plugins/PluginCreator.hpp) ------------------
AUREA_JNI jstring AUREA_FN(nativePluginCreatorInfo)(JNIEnv* env, jclass, jlong handle) {
    const NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.plugin_creator_info() : std::string("{\"templates\":[],\"icons\":[],\"stackable\":[]}"));
}

/// Confere o rascunho e desenha a prévia: RGBA8 em `out` (se couber), largura e
/// altura em `outSize`; devolve o relatório em JSON (PluginCreator::report_json).
AUREA_JNI jstring AUREA_FN(nativePreviewPluginDraft)(JNIEnv* env, jclass, jlong handle, jstring folder, jint width,
                                                     jint height, jobject out, jintArray outSize) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf8_jstring(env, "{\"ok\":false,\"code\":\"engine\",\"message\":\"motor\",\"errors\":[]}");
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const std::string report = c->engine.preview_plugin_draft(plugin_utf8(env, folder).c_str(), static_cast<u32>(std::max(0, width)),
                                                              static_cast<u32>(std::max(0, height)), rgba, w, h);
    auto* dst = out ? static_cast<u8*>(buffer_ptr(env, out)) : nullptr;
    const bool fits = dst && !rgba.empty() && static_cast<jlong>(rgba.size()) <= buffer_capacity(env, out);
    if (fits) std::memcpy(dst, rgba.data(), rgba.size());
    if (outSize && env->GetArrayLength(outSize) >= 2) {
        const jint wh[2] = {fits ? static_cast<jint>(w) : 0, fits ? static_cast<jint>(h) : 0};
        env->SetIntArrayRegion(outSize, 0, 2, wh);
    }
    return utf8_jstring(env, report);
}

AUREA_JNI jstring AUREA_FN(nativePackPluginDraft)(JNIEnv* env, jclass, jlong handle, jstring folder, jstring outPath) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf8_jstring(env, "{\"ok\":false,\"code\":\"engine\",\"message\":\"motor\",\"errors\":[]}");
    return utf8_jstring(env, c->engine.pack_plugin_draft(plugin_utf8(env, folder).c_str(), plugin_utf8(env, outPath).c_str()));
}

AUREA_JNI jstring AUREA_FN(nativeEffectCategories)(JNIEnv* env, jclass, jlong handle, jstring request) {
    const NativeContext* c = ctx_of(handle);
    if (!c) return utf_string(env, "{\"ok\":false,\"error\":\"storage\",\"categories\":[]}");
    return utf8_jstring(env, effect_categories::handle(c->engine.documents_directory(), plugin_utf8(env, request)));
}

AUREA_JNI jboolean AUREA_FN(nativeSetPluginEnabled)(JNIEnv* env, jclass, jlong handle, jstring id, jboolean on) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_plugin_enabled(plugin_utf8(env, id).c_str(), on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jboolean AUREA_FN(nativeSetPluginPermissions)(JNIEnv* env, jclass, jlong handle, jstring id, jint mask) {
    NativeContext* c = ctx_of(handle);
    return c && c->engine.set_plugin_permissions(plugin_utf8(env, id).c_str(), static_cast<u32>(mask)) ? JNI_TRUE : JNI_FALSE;
}

AUREA_JNI jstring AUREA_FN(nativePluginCall)(JNIEnv* env, jclass, jlong handle, jstring id, jstring fn, jstring args, jstring locale) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf8_jstring(env, "{\"ok\":false,\"value\":null,\"error\":{\"name\":\"Error\",\"message\":\"motor\",\"text\":\"motor\"}}");
    return utf8_jstring(env, c->engine.plugin_call(plugin_utf8(env, id).c_str(), plugin_utf8(env, fn).c_str(),
                                                   plugin_utf8(env, args).c_str(), plugin_utf8(env, locale).c_str()));
}

AUREA_JNI jstring AUREA_FN(nativePluginEvent)(JNIEnv* env, jclass, jlong handle, jstring id, jstring control, jstring kind,
                                              jstring value, jstring locale) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf8_jstring(env, "{\"ok\":false,\"value\":null,\"error\":{\"name\":\"Error\",\"message\":\"motor\",\"text\":\"motor\"}}");
    return utf8_jstring(env, c->engine.plugin_event(plugin_utf8(env, id).c_str(), plugin_utf8(env, control).c_str(),
                                                    plugin_utf8(env, kind).c_str(), plugin_utf8(env, value).c_str(),
                                                    plugin_utf8(env, locale).c_str()));
}

AUREA_JNI jstring AUREA_FN(nativePluginOpenPanel)(JNIEnv* env, jclass, jlong handle, jstring id, jstring panel, jstring locale) {
    NativeContext* c = ctx_of(handle);
    if (!c) return utf8_jstring(env, "{\"ok\":false,\"value\":null,\"error\":{\"name\":\"Error\",\"message\":\"motor\",\"text\":\"motor\"}}");
    return utf8_jstring(env, c->engine.plugin_open_panel(plugin_utf8(env, id).c_str(), plugin_utf8(env, panel).c_str(),
                                                         plugin_utf8(env, locale).c_str()));
}

AUREA_JNI jstring AUREA_FN(nativePluginState)(JNIEnv* env, jclass, jlong handle, jstring id) {
    NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.plugin_state(plugin_utf8(env, id).c_str()) : std::string("{}"));
}

AUREA_JNI jstring AUREA_FN(nativePluginConsole)(JNIEnv* env, jclass, jlong handle, jstring id) {
    NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.plugin_console(plugin_utf8(env, id).c_str()) : std::string("[]"));
}

AUREA_JNI void AUREA_FN(nativePluginClearConsole)(JNIEnv* env, jclass, jlong handle, jstring id) {
    if (NativeContext* c = ctx_of(handle)) c->engine.plugin_clear_console(plugin_utf8(env, id).c_str());
}

AUREA_JNI void AUREA_FN(nativePluginCancel)(JNIEnv* env, jclass, jlong handle, jstring id) {
    if (NativeContext* c = ctx_of(handle)) c->engine.plugin_cancel(plugin_utf8(env, id).c_str());
}

AUREA_JNI void AUREA_FN(nativePluginReload)(JNIEnv* env, jclass, jlong handle, jstring id) {
    if (NativeContext* c = ctx_of(handle)) c->engine.plugin_reload(plugin_utf8(env, id).c_str());
}

// Omega chrome (área 02): moldura do editor (EngineOmegaChrome.cpp).
AUREA_JNI jstring AUREA_FN(nativeCompositionTrail)(JNIEnv* env, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return utf8_jstring(env, c ? c->engine.composition_trail() : std::string());
}

AUREA_JNI jlong AUREA_FN(nativeQueryTransportNavigation)(JNIEnv*, jclass, jlong handle, jlong layer,
        jlong frame, jint direction) {
    NativeContext* c = ctx_of(handle);
    i64 target = 0;
    return c && c->engine.query_transport_navigation(static_cast<u64>(layer), static_cast<i64>(frame),
                                                     static_cast<i32>(direction), target)
        ? static_cast<jlong>(target) : -1;
}

AUREA_JNI jint AUREA_FN(nativeQueryMultiTimeActions)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jlong frame) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.query_multi_time_actions(v.data(), static_cast<u32>(v.size()), frame)) : 0;
}

AUREA_JNI jint AUREA_FN(nativeCopiedStyleParts)(JNIEnv*, jclass, jlong handle) {
    NativeContext* c = ctx_of(handle);
    return c ? static_cast<jint>(c->engine.copied_style_parts()) : 0;
}

AUREA_JNI jint AUREA_FN(nativePasteStyleParts)(JNIEnv* env, jclass, jlong handle, jlongArray ids, jint parts) {
    NativeContext* c = ctx_of(handle);
    const auto v = jlongs(env, ids);
    return c ? static_cast<jint>(c->engine.paste_style_parts(v.data(), static_cast<u32>(v.size()), static_cast<u32>(parts))) : 0;
}

AUREA_JNI void AUREA_FN(nativeSetPreviewView)(JNIEnv* env, jclass, jlong handle, jint mode, jlongArray ids, jboolean pixel) {
    NativeContext* c = ctx_of(handle);
    if (!c) return;
    const auto v = jlongs(env, ids);
    c->engine.set_preview_view(static_cast<u32>(mode), v.data(), static_cast<u32>(v.size()), pixel == JNI_TRUE);
}

AUREA_JNI void AUREA_FN(nativeSetPreviewSurround)(JNIEnv*, jclass, jlong handle, jint rgb) {
    if (NativeContext* c = ctx_of(handle)) c->engine.set_preview_surround(static_cast<i32>(rgb));
}

#if !defined(__ANDROID__)
// Aurea PC: o backend de um handle para a bomba de quadros da UI
// (platform/desktop/DesktopFrames.cpp). Nulo antes do nativeInitialize e
// depois do nativeShutdown; a UI para a bomba antes do nativeDestroy.
aurea::GPUBackend* aurea_desktop_backend(jlong handle) noexcept {
    NativeContext* c = ctx_of(handle);
    return c && c->initialized ? c->engine.gpu() : nullptr;
}
#endif

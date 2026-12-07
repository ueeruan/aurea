package com.aurea.aurea.presets

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.Preview
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.view.PreviewView
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.aurea.aurea.R
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.RGBLuminanceSource
import com.google.zxing.ReaderException
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicReference

// =============================================================================
//  1.1.5 — o leitor de QR dos presets (só Android: CameraX + ZXing). No PC
//  (desktop/) este arquivo é trocado por um equivalente sem câmera.
// =============================================================================

/** Este aparelho tem leitor de câmera (o PC não). */
internal const val presetQrCameraAvailable = true

private val qrHints = mapOf(
    DecodeHintType.POSSIBLE_FORMATS to listOf(BarcodeFormat.QR_CODE),
    DecodeHintType.TRY_HARDER to true,
)

/**
 * A prévia da câmera de trás lendo QR. Cada texto novo lido chega UMA vez em
 * [onCode] (na thread da UI); quem chama decide se é um preset. Pede a
 * permissão da câmera ao aparecer; recusada, mostra o aviso e o resto da folha
 * (imagem, colar) continua valendo.
 */
@Composable
internal fun PresetQrCameraView(modifier: Modifier, onCode: (String) -> Unit) {
    val context = LocalContext.current
    val owner = LocalLifecycleOwner.current
    var granted by remember {
        mutableStateOf(ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED)
    }
    var denied by remember { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        granted = ok
        denied = !ok
    }
    LaunchedEffect(Unit) { if (!granted) ask.launch(Manifest.permission.CAMERA) }
    if (!granted) {
        Box(modifier, contentAlignment = Alignment.Center) {
            if (denied) Text(
                stringResource(R.string.pqr_camera_denied),
                modifier = Modifier.padding(16.dp),
                textAlign = TextAlign.Center,
                style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)),
            )
        }
        return
    }
    val preview = remember { PreviewView(context).apply { scaleType = PreviewView.ScaleType.FILL_CENTER } }
    val last = remember { AtomicReference<String?>(null) }
    DisposableEffect(owner) {
        val executor = Executors.newSingleThreadExecutor()
        val main = ContextCompat.getMainExecutor(context)
        val future = ProcessCameraProvider.getInstance(context)
        var provider: ProcessCameraProvider? = null
        var disposed = false
        future.addListener({
            if (disposed) return@addListener
            val p = runCatching { future.get() }.getOrNull() ?: return@addListener
            provider = p
            val usePreview = Preview.Builder().build().also { it.setSurfaceProvider(preview.surfaceProvider) }
            val analysis = ImageAnalysis.Builder()
                .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
                .build()
            val reader = QRCodeReader()
            analysis.setAnalyzer(executor) { image ->
                try {
                    val plane = image.planes[0]
                    val buffer = plane.buffer
                    val w = image.width
                    val h = image.height
                    val data = ByteArray(w * h)
                    for (y in 0 until h) {
                        buffer.position(y * plane.rowStride)
                        buffer.get(data, y * w, w)
                    }
                    val source = PlanarYUVLuminanceSource(data, w, h, 0, 0, w, h, false)
                    val text = try {
                        reader.decode(BinaryBitmap(HybridBinarizer(source)), qrHints).text
                    } catch (_: ReaderException) {
                        null
                    } finally {
                        reader.reset()
                    }
                    if (text != null && last.getAndSet(text) != text) main.execute { if (!disposed) onCode(text) }
                } catch (_: RuntimeException) {
                    // Quadro estranho (plano curto): o próximo serve.
                } finally {
                    image.close()
                }
            }
            runCatching {
                p.unbindAll()
                p.bindToLifecycle(owner, CameraSelector.DEFAULT_BACK_CAMERA, usePreview, analysis)
            }
        }, main)
        onDispose {
            disposed = true
            runCatching { provider?.unbindAll() }
            executor.shutdown()
        }
    }
    AndroidView(factory = { preview }, modifier = modifier)
}

/** O texto do QR numa imagem (um print do QR que chegou no mensageiro). null = nenhum QR. */
internal fun decodeQrFromImage(context: Context, uri: Uri): String? = runCatching {
    // Lado maior até ~1600 px: QR de print continua nítido e a memória fica pequena.
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    context.contentResolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, bounds) }
    var sample = 1
    while (maxOf(bounds.outWidth, bounds.outHeight) / sample > 1600) sample *= 2
    val bitmap: Bitmap = context.contentResolver.openInputStream(uri)?.use {
        BitmapFactory.decodeStream(it, null, BitmapFactory.Options().apply { inSampleSize = sample })
    } ?: return null
    val pixels = IntArray(bitmap.width * bitmap.height)
    bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
    val source = RGBLuminanceSource(bitmap.width, bitmap.height, pixels)
    bitmap.recycle()
    try {
        QRCodeReader().decode(BinaryBitmap(HybridBinarizer(source)), qrHints).text
    } catch (_: ReaderException) {
        // QR claro em fundo escuro (tema escuro do mensageiro): tenta invertido.
        try { QRCodeReader().decode(BinaryBitmap(HybridBinarizer(source.invert())), qrHints).text } catch (_: ReaderException) { null }
    }
}.getOrNull()

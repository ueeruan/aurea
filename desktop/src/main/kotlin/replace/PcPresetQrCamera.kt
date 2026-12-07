package com.aurea.aurea.presets

import android.content.Context
import android.net.Uri
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.RGBLuminanceSource
import com.google.zxing.ReaderException
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import java.io.File
import javax.imageio.ImageIO

// =============================================================================
//  Aurea PC: troca de `presets/PresetQrCamera.kt` (CameraX só existe no
//  Android). O PC não tem leitor de câmera; ler o QR de uma imagem e colar o
//  link continuam iguais.
// =============================================================================

internal const val presetQrCameraAvailable = false

@Composable
internal fun PresetQrCameraView(modifier: Modifier, onCode: (String) -> Unit) = Unit

internal fun decodeQrFromImage(context: Context, uri: Uri): String? = runCatching {
    val path = uri.path ?: return null
    val image = ImageIO.read(File(path)) ?: return null
    val pixels = image.getRGB(0, 0, image.width, image.height, null, 0, image.width)
    val hints = mapOf(DecodeHintType.POSSIBLE_FORMATS to listOf(BarcodeFormat.QR_CODE), DecodeHintType.TRY_HARDER to true)
    val source = RGBLuminanceSource(image.width, image.height, pixels)
    try {
        QRCodeReader().decode(BinaryBitmap(HybridBinarizer(source)), hints).text
    } catch (_: ReaderException) {
        try { QRCodeReader().decode(BinaryBitmap(HybridBinarizer(source.invert())), hints).text } catch (_: ReaderException) { null }
    }
}.getOrNull()

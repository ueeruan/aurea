@file:Suppress("unused", "UNUSED_PARAMETER")

package android.graphics

/** GIF animado da prévia de exportação: no PC a imagem parada (primeiro quadro). */
class ImageDecoder private constructor() {
    class Source internal constructor(internal val uri: android.net.Uri)
    companion object {
        @JvmStatic fun createSource(cr: android.content.ContentResolver, uri: android.net.Uri) = Source(uri)
        @JvmStatic fun decodeDrawable(src: Source): Any = Any()
        const val ALLOCATOR_DEFAULT = 0
        const val ALLOCATOR_SOFTWARE = 1
        @JvmStatic fun decodeBitmap(src: Source): Bitmap =
            android.content.ContentResolver.app.openInputStream(src.uri)?.use { BitmapFactory.decodeStream(it) } ?: throw java.io.IOException("${src.uri}")
        @JvmStatic fun decodeBitmap(src: Source, listener: (ImageDecoder, ImageInfo, Source) -> Unit): Bitmap {
            val full = decodeBitmap(src)
            val decoder = ImageDecoder()
            listener(decoder, ImageInfo(android.util.Size(full.width, full.height)), src)
            val w = decoder.targetWidth; val h = decoder.targetHeight
            return if (w <= 0 || h <= 0 || (w == full.width && h == full.height)) full else Bitmap.createScaledBitmap(full, w, h, true)
        }
    }
    class ImageInfo internal constructor(val size: android.util.Size)
    private var targetWidth = 0
    private var targetHeight = 0
    var allocator: Int = ALLOCATOR_DEFAULT
    fun setTargetSize(width: Int, height: Int) { targetWidth = width; targetHeight = height }
}

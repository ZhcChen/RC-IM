package com.redcode.im.androidapp

import android.graphics.Bitmap
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File

/** Optional device screenshots of fixture screens; these are not backend acceptance evidence. */
internal fun captureUiAlignmentEvidence(name: String) {
    if (InstrumentationRegistry.getArguments().getString("captureUiEvidence") != "true") return
    val instrumentation = InstrumentationRegistry.getInstrumentation()
    instrumentation.uiAutomation.waitForIdle(500, 3_000)
    val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
    try {
        val directory = File(instrumentation.targetContext.getExternalFilesDir(null), "ui-alignment-evidence")
        check(directory.isDirectory || directory.mkdirs())
        File(directory, "$name.png").outputStream().use {
            check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it))
        }
    } finally {
        bitmap.recycle()
    }
}

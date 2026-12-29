package com.redcode.im.androidapp.feature.chat

import android.content.Context
import android.media.MediaMetadataRetriever
import android.media.MediaRecorder
import android.os.Build
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

data class AudioRecordingResult(
    val path: String,
    val durationMs: Long,
)

interface AudioRecorder {
    suspend fun start(outputPath: String)

    suspend fun stop(): AudioRecordingResult

    fun cancel()
}

class AndroidMediaRecorderAudioRecorder(
    private val context: Context,
) : AudioRecorder {
    private val lock = Any()
    private var recorder: MediaRecorder? = null
    private var outputPath: String? = null

    override suspend fun start(outputPath: String) {
        withContext(Dispatchers.Main) {
            cancel()
            val directory = File(outputPath).parentFile
            directory?.mkdirs()
            val next =
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    MediaRecorder(context)
                } else {
                    @Suppress("DEPRECATION")
                    MediaRecorder()
                }
            try {
                next.setAudioSource(MediaRecorder.AudioSource.MIC)
                next.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4)
                next.setAudioEncoder(MediaRecorder.AudioEncoder.AAC)
                next.setAudioSamplingRate(SAMPLING_RATE)
                next.setAudioEncodingBitRate(ENCODING_BIT_RATE)
                next.setOutputFile(outputPath)
                next.prepare()
                next.start()
            } catch (error: Throwable) {
                runCatching { next.release() }
                throw error
            }
            synchronized(lock) {
                recorder = next
                this@AndroidMediaRecorderAudioRecorder.outputPath = outputPath
            }
        }
    }

    override suspend fun stop(): AudioRecordingResult =
        withContext(Dispatchers.IO) {
            val (current, path) =
                synchronized(lock) {
                    val c = recorder ?: error(AppText.string(R.string.g1_recording_not_started))
                    val p = outputPath ?: error(AppText.string(R.string.g1_recording_path_empty))
                    recorder = null
                    outputPath = null
                    c to p
                }
            try {
                current.stop()
            } catch (_: RuntimeException) {
                File(path).delete()
                throw IllegalArgumentException(AppText.string(R.string.g1_recording_too_short))
            } finally {
                current.release()
            }
            val durationMs = readDurationMs(path)
            if (durationMs <= 0) {
                File(path).delete()
                throw IllegalArgumentException(AppText.string(R.string.g1_recording_file_invalid))
            }
            AudioRecordingResult(path = path, durationMs = durationMs)
        }

    override fun cancel() {
        val (current, path) =
            synchronized(lock) {
                val c = recorder ?: return
                val p = outputPath
                recorder = null
                outputPath = null
                c to p
            }
        runCatching { current.stop() }
        runCatching { current.release() }
        path?.let { File(it).delete() }
    }

    private fun readDurationMs(path: String): Long {
        val retriever = MediaMetadataRetriever()
        return try {
            retriever.setDataSource(path)
            retriever
                .extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION)
                ?.toLongOrNull()
                ?: 0L
        } catch (_: Throwable) {
            0L
        } finally {
            runCatching { retriever.release() }
        }
    }

    private companion object {
        const val SAMPLING_RATE = 44_100
        const val ENCODING_BIT_RATE = 96_000
    }
}

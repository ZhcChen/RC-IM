package com.redcode.im.androidapp.feature.chat

import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * 将本地语音文件（M4A/AAC/OGG/Opus/MP3/WAV/AMR 等）解码为 TinyASR 所需的 16 kHz 单声道 float32 PCM（[-1, 1]）。
 * - RIFF/WAVE PCM 文件走纯 Kotlin 快速路径（同样适用于 JVM 单测）；
 * - 其他封装格式走 Android 系统 `MediaExtractor` + `MediaCodec`，无需引入 FFmpeg。
 */
object AudioPcmDecoder {
    const val TARGET_SAMPLE_RATE = 16_000
    private const val MAX_OUTPUT_SAMPLES = TARGET_SAMPLE_RATE * 60 * 30 // 最长 30 分钟

    fun decodeTo16kMonoFloat(audioPath: String): FloatArray {
        val file = File(audioPath)
        if (!file.isFile || file.length() <= 0L) {
            throw VoiceTranscriptionException(AppText.string(R.string.g1_recording_file_invalid))
        }
        tryDecodeWavFastPath(file)?.let { return it }
        return decodeViaMediaCodec(audioPath)
    }

    private fun decodeViaMediaCodec(inputPath: String): FloatArray {
        val extractor = MediaExtractor()
        var codec: MediaCodec? = null
        try {
            extractor.setDataSource(inputPath)
            val trackIndex =
                (0 until extractor.trackCount).firstOrNull { index ->
                    val mime = extractor.getTrackFormat(index).getString(MediaFormat.KEY_MIME).orEmpty()
                    mime.startsWith("audio/")
                } ?: throw VoiceTranscriptionException(AppText.string(R.string.g1_recording_no_audio_track))
            val inputFormat = extractor.getTrackFormat(trackIndex)
            extractor.selectTrack(trackIndex)
            val mime =
                inputFormat.getString(MediaFormat.KEY_MIME)
                    ?: throw VoiceTranscriptionException(AppText.string(R.string.g1_recording_codec_unrecognized))
            codec = MediaCodec.createDecoderByType(mime)
            codec.configure(inputFormat, null, null, 0)
            codec.start()

            var sampleRate = inputFormat.getInteger(MediaFormat.KEY_SAMPLE_RATE).coerceAtLeast(1)
            var channelCount = inputFormat.getInteger(MediaFormat.KEY_CHANNEL_COUNT).coerceAtLeast(1)
            val mono = FloatArrayBuilder(sampleRate * 8)
            var inputDone = false
            var outputDone = false
            val bufferInfo = MediaCodec.BufferInfo()

            while (!outputDone) {
                if (!inputDone) {
                    val inputIndex = codec.dequeueInputBuffer(10_000)
                    if (inputIndex >= 0) {
                        val inputBuffer = codec.getInputBuffer(inputIndex) ?: continue
                        val size = extractor.readSampleData(inputBuffer, 0)
                        if (size < 0) {
                            codec.queueInputBuffer(
                                inputIndex,
                                0,
                                0,
                                0,
                                MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                            )
                            inputDone = true
                        } else {
                            codec.queueInputBuffer(inputIndex, 0, size, extractor.sampleTime, 0)
                            extractor.advance()
                        }
                    }
                }

                when (val outputIndex = codec.dequeueOutputBuffer(bufferInfo, 10_000)) {
                    MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        val outputFormat = codec.outputFormat
                        sampleRate = outputFormat.getInteger(MediaFormat.KEY_SAMPLE_RATE).coerceAtLeast(1)
                        channelCount = outputFormat.getInteger(MediaFormat.KEY_CHANNEL_COUNT).coerceAtLeast(1)
                    }

                    MediaCodec.INFO_TRY_AGAIN_LATER -> Unit

                    else -> {
                        if (outputIndex < 0) continue
                        val outputBuffer = codec.getOutputBuffer(outputIndex)
                        val isCodecConfig = bufferInfo.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG != 0
                        if (outputBuffer != null && bufferInfo.size > 0 && !isCodecConfig) {
                            outputBuffer.position(bufferInfo.offset)
                            outputBuffer.limit(bufferInfo.offset + bufferInfo.size)
                            outputBuffer.order(ByteOrder.LITTLE_ENDIAN)
                            val ch = channelCount.coerceAtLeast(1)
                            val totalShorts = bufferInfo.size / 2
                            val raw = ShortArray(totalShorts)
                            outputBuffer.asShortBuffer().get(raw)
                            val frames = totalShorts / ch
                            val inv = 1.0f / (32768.0f * ch)
                            var idx = 0
                            for (f in 0 until frames) {
                                var sum = 0
                                for (c in 0 until ch) {
                                    sum += raw[idx++]
                                }
                                mono.append(sum * inv)
                            }
                        }
                        codec.releaseOutputBuffer(outputIndex, false)
                        if (bufferInfo.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                            outputDone = true
                        }
                    }
                }
            }
            codec.stop()
            val rawMono = mono.toFloatArray()
            return resampleLinear(rawMono, sampleRate, TARGET_SAMPLE_RATE)
        } finally {
            runCatching { codec?.release() }
            runCatching { extractor.release() }
        }
    }

    internal fun tryDecodeWavFastPath(file: File): FloatArray? {
        if (file.length() < 44L || file.length() > 128L * 1024L * 1024L) return null
        val bytes = file.readBytes()
        if (bytes.size < 44) return null
        if (bytes[0] != 'R'.code.toByte() || bytes[1] != 'I'.code.toByte() ||
            bytes[2] != 'F'.code.toByte() || bytes[3] != 'F'.code.toByte()
        ) {
            return null
        }
        if (bytes[8] != 'W'.code.toByte() || bytes[9] != 'A'.code.toByte() ||
            bytes[10] != 'V'.code.toByte() || bytes[11] != 'E'.code.toByte()
        ) {
            return null
        }
        val bb = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        var offset = 12
        var audioFormat = 0
        var channels = 0
        var sampleRate = 0
        var bitsPerSample = 0
        var dataOffset = -1
        var dataSize = 0
        while (offset + 8 <= bytes.size) {
            val id = String(bytes, offset, 4, Charsets.US_ASCII)
            val chunkSize = bb.getInt(offset + 4)
            val bodyStart = offset + 8
            if (chunkSize < 0 || bodyStart + chunkSize > bytes.size) break
            when (id) {
                "fmt " -> if (chunkSize >= 16) {
                    audioFormat = bb.getShort(bodyStart).toInt() and 0xFFFF
                    channels = bb.getShort(bodyStart + 2).toInt() and 0xFFFF
                    sampleRate = bb.getInt(bodyStart + 4)
                    bitsPerSample = bb.getShort(bodyStart + 14).toInt() and 0xFFFF
                }
                "data" -> {
                    dataOffset = bodyStart
                    dataSize = chunkSize
                    break
                }
            }
            offset = bodyStart + chunkSize + (chunkSize and 1)
        }
        if (audioFormat != 1 || bitsPerSample != 16 || channels <= 0 || sampleRate <= 0 || dataOffset < 0) {
            return null
        }
        val frameBytes = channels * 2
        val frames = dataSize / frameBytes
        val mono = FloatArray(frames)
        val inv = 1.0f / (32768.0f * channels)
        var pos = dataOffset
        for (i in 0 until frames) {
            var sum = 0
            for (c in 0 until channels) {
                sum += bb.getShort(pos)
                pos += 2
            }
            mono[i] = sum * inv
        }
        return resampleLinear(mono, sampleRate, TARGET_SAMPLE_RATE)
    }

    internal fun resampleLinear(input: FloatArray, srcRate: Int, dstRate: Int): FloatArray {
        if (input.isEmpty() || srcRate <= 0 || dstRate <= 0) return FloatArray(0)
        if (srcRate == dstRate) {
            return if (input.size <= MAX_OUTPUT_SAMPLES) input else input.copyOf(MAX_OUTPUT_SAMPLES)
        }
        val ratio = srcRate.toDouble() / dstRate.toDouble()
        val outLen = minOf(((input.size.toDouble()) / ratio).toInt().coerceAtLeast(1), MAX_OUTPUT_SAMPLES)
        val out = FloatArray(outLen)
        val lastIdx = input.size - 1
        for (i in 0 until outLen) {
            val srcPos = i * ratio
            val idx0 = srcPos.toInt().coerceIn(0, lastIdx)
            val idx1 = (idx0 + 1).coerceAtMost(lastIdx)
            val frac = (srcPos - idx0).toFloat()
            out[i] = input[idx0] + (input[idx1] - input[idx0]) * frac
        }
        return out
    }

    private class FloatArrayBuilder(initialCapacity: Int) {
        private var data = FloatArray(initialCapacity.coerceAtLeast(4096))
        private var size = 0

        fun append(value: Float) {
            if (size >= data.size) {
                data = data.copyOf((data.size * 2).coerceAtLeast(4096))
            }
            data[size++] = value
        }

        fun toFloatArray(): FloatArray = data.copyOf(size)
    }
}

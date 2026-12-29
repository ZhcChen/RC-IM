package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.AppLanguage
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileOutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.zip.GZIPOutputStream
import kotlin.concurrent.thread
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class TinyAsrCoreTest {
    @get:Rule
    val tempFolder = TemporaryFolder()

    @Test
    fun manifestDeserialization_matchesExactApiWireContract() {
        val wireJson =
            """
            {
              "enabled": true,
              "base_url": "",
              "download_path": "/settings/asr-models/download",
              "download_url_path": "/settings/asr-models/download-url",
              "runtime_files": {
                "lid": {"file": "tinylid.bin.gz", "size": 3880000, "sha256": "aaaa"},
                "vad": {"file": "silero_vad.onnx.gz", "size": 1940000, "sha256": "bbbb"},
                "para": {"file": "tinypar.tpar.gz", "size": 710000, "sha256": "cccc"}
              },
              "packs": [
                {"id": "es", "name": "西班牙语", "file": "es.tzf.gz", "size": 32500000, "sha256": "dddd", "languages": ["es"], "enabled": true}
              ]
            }
            """.trimIndent()
        val json = kotlinx.serialization.json.Json { ignoreUnknownKeys = true }
        val manifest = json.decodeFromString<AsrModelsManifest>(wireJson)
        assertTrue(manifest.enabled)
        assertEquals("tinylid.bin.gz", manifest.runtime.lid.file)
        assertEquals(3880000L, manifest.runtime.lid.sizeBytes)
        assertEquals("西班牙语", manifest.packs.single().label)
        assertEquals(32500000L, manifest.packs.single().sizeBytes)

        val dlWire = """{"file":"es.tzf.gz","url":"https://dl.imchatly.com/asr/tinyasr/es.tzf.gz","size":32500000,"sha256":"dddd","expires_in":3600}"""
        val dl = json.decodeFromString<AsrDownloadUrlResponse>(dlWire)
        assertEquals(3600L, dl.expiresInSeconds)
        assertEquals("https://dl.imchatly.com/asr/tinyasr/es.tzf.gz", dl.url)
    }

    @Test
    fun transcriptAssembler_respectsJoinAndParagraphs() {
        val raw =
            """
            [
              [{"text":"Hello","start":0.1,"end":0.4},{"text":"world","start":0.5,"end":0.8},{"text":",","start":0.8,"end":0.85,"join":true}],
              [{"text":"\n\n","start":0.9,"end":0.9,"join":true},{"text":"你","start":1.0,"end":1.2,"join":true},{"text":"好","start":1.2,"end":1.4,"join":true},{"text":"！","start":1.4,"end":1.5,"join":true}]
            ]
            """.trimIndent()
        assertEquals("Hello world,\n\n你好！", TinyAsrTranscriptAssembler.assemble(raw))
        assertEquals("", TinyAsrTranscriptAssembler.assemble("[]"))
        assertEquals("es" to 0.9812f, TinyAsrTranscriptAssembler.parseDetectedLanguage("es:0.9812"))
        assertNull(TinyAsrTranscriptAssembler.parseDetectedLanguage(null))
        assertNull(TinyAsrTranscriptAssembler.parseDetectedLanguage("invalid"))
    }

    @Test
    fun languageSelector_ordersChineseScriptByUiLanguageAndResolvesFallback() {
        val packs =
            listOf(
                AsrLanguagePackSpec("es", "西班牙语", "es.tzf.gz", 10, "", listOf("es"), true),
                AsrLanguagePackSpec("zh", "中文", "zh.tzf.gz", 10, "", listOf("zh-Hans", "zh-Hant"), true),
                AsrLanguagePackSpec("en", "英语", "en.tzf.gz", 10, "", listOf("en"), true),
            )
        val simp = TinyAsrLanguageSelector.buildCandidateList(packs, AppLanguage.SimplifiedChinese)
        assertTrue(simp.startsWith("zh-Hans,zh-Hant,"))

        val trad = TinyAsrLanguageSelector.buildCandidateList(packs, AppLanguage.TraditionalChinese)
        assertTrue(trad.startsWith("zh-Hant,zh-Hans,"))

        val matchedEs = TinyAsrLanguageSelector.findPackForLanguage(packs, "ES", AppLanguage.SimplifiedChinese)
        assertEquals("es", matchedEs?.first?.id)
        assertEquals("es", matchedEs?.second)

        val matchedZhTrad = TinyAsrLanguageSelector.findPackForLanguage(packs, "zh", AppLanguage.TraditionalChinese)
        assertEquals("zh", matchedZhTrad?.first?.id)
        assertEquals("zh-Hant", matchedZhTrad?.second)

        val fallback = TinyAsrLanguageSelector.fallbackPackAndLanguage(packs, AppLanguage.Spanish)
        assertEquals("es", fallback?.first?.id)
        assertEquals("es", fallback?.second)
    }

    @Test
    fun audioPcmDecoder_decodesStereoWavAndResamplesTo16k() {
        val wavFile = File(tempFolder.root, "sample.wav")
        val srcRate = 32_000
        val frames = 320 // 10ms @ 32kHz -> 160 samples @ 16kHz
        val dataSize = frames * 2 * 2
        val bb = ByteBuffer.allocate(44 + dataSize).order(ByteOrder.LITTLE_ENDIAN)
        bb.put("RIFF".toByteArray(Charsets.US_ASCII))
        bb.putInt(36 + dataSize)
        bb.put("WAVE".toByteArray(Charsets.US_ASCII))
        bb.put("fmt ".toByteArray(Charsets.US_ASCII))
        bb.putInt(16)
        bb.putShort(1) // PCM
        bb.putShort(2) // stereo
        bb.putInt(srcRate)
        bb.putInt(srcRate * 4)
        bb.putShort(4)
        bb.putShort(16)
        bb.put("data".toByteArray(Charsets.US_ASCII))
        bb.putInt(dataSize)
        repeat(frames) {
            bb.putShort(16384)
            bb.putShort(16384)
        }
        FileOutputStream(wavFile).use { it.write(bb.array()) }

        val pcm = AudioPcmDecoder.decodeTo16kMonoFloat(wavFile.absolutePath)
        assertEquals(160, pcm.size)
        assertEquals(0.5f, pcm[0], 0.01f)
        assertEquals(0.5f, pcm[pcm.lastIndex], 0.01f)
    }

    @Test
    fun modelManager_downloadsVerifiesSha256GunzipsAndClearsLegacyCache() =
        runTest {
            val plain = "hello-tinyasr-model-payload".toByteArray(Charsets.UTF_8)
            val gzBytes =
                ByteArrayOutputStream().use { bos ->
                    GZIPOutputStream(bos).use { it.write(plain) }
                    bos.toByteArray()
                }
            val gzSha =
                MessageDigest.getInstance("SHA-256")
                    .digest(gzBytes)
                    .joinToString("") { "%02x".format(it.toInt() and 0xff) }

            val server = ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))
            val port = server.localPort
            val serverThread =
                thread(start = true) {
                    repeat(2) {
                        runCatching {
                            server.accept().use { sock ->
                                val reader = sock.getInputStream().bufferedReader()
                                while (true) {
                                    val line = reader.readLine() ?: break
                                    if (line.isEmpty()) break
                                }
                                val header =
                                    "HTTP/1.1 200 OK\r\nContent-Length: ${gzBytes.size}\r\nConnection: close\r\n\r\n"
                                sock.getOutputStream().write(header.toByteArray(Charsets.US_ASCII))
                                sock.getOutputStream().write(gzBytes)
                                sock.getOutputStream().flush()
                            }
                        }
                    }
                }

            val modelsDir = File(tempFolder.root, "asr-models")
            val legacyDir = File(tempFolder.root, "models").apply {
                mkdirs()
                File(this, "old-sherpa.onnx").writeBytes(ByteArray(1024))
            }
            val manager = TinyAsrModelManager(modelsDir = modelsDir, legacySherpaDir = legacyDir)
            val spec = AsrModelFileSpec("es.tzf.gz", gzBytes.size.toLong(), gzSha)
            val manifest =
                AsrModelsManifest(
                    enabled = true,
                    baseUrl = "http://127.0.0.1:$port",
                    runtime =
                        AsrRuntimeManifest(
                            lid = AsrModelFileSpec("tinylid.bin.gz"),
                            vad = AsrModelFileSpec("silero_vad.onnx.gz"),
                            para = AsrModelFileSpec("tinypar.tpar.gz"),
                        ),
                    packs = listOf(AsrLanguagePackSpec("es", "Spanish", "es.tzf.gz", gzBytes.size.toLong(), gzSha, listOf("es"), true)),
                )

            val extracted = manager.ensureFile(manifest, spec)
            assertTrue(extracted.isFile)
            assertEquals("es.tzf", extracted.name)
            assertEquals(plain.decodeToString(), extracted.readText())
            assertTrue(manager.isFileCached(spec))
            assertTrue(manager.cacheSizeBytes() >= plain.size + 1024L)

            // 损坏 SHA-256 必须拒绝落盘
            val badSpec = AsrModelFileSpec("bad.tzf.gz", gzBytes.size.toLong(), "0".repeat(64))
            var failed = false
            try {
                manager.ensureFile(manifest, badSpec)
            } catch (_: VoiceTranscriptionException) {
                failed = true
            }
            assertTrue(failed)
            assertFalse(manager.localFileFor("bad.tzf.gz").exists())

            manager.clearCache()
            assertEquals(0L, manager.cacheSizeBytes())
            assertFalse(legacyDir.exists())

            server.close()
            serverThread.join(2000)
        }

    @Test
    fun transcriptCacheStore_persistsAndClears() =
        runTest {
            val file = File(tempFolder.root, "asr-transcripts/cache.json")
            val store1 = FileVoiceTranscriptCacheStore(file)
            assertNull(store1.get("att-1"))
            store1.put("att-1", "Hola mundo")
            assertEquals("Hola mundo", store1.get("att-1"))

            val store2 = FileVoiceTranscriptCacheStore(file)
            assertEquals("Hola mundo", store2.get("att-1"))

            store2.clear()
            assertNull(store2.get("att-1"))
            assertFalse(file.exists())
        }
}

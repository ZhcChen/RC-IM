package com.redcode.im.androidapp.data.media

import org.junit.Assert.assertEquals
import org.junit.Test

class MimeGuessTest {
    @Test
    fun commonExtensions_areMapped() {
        mapOf(
            "a.jpg" to "image/jpeg", "a.JPEG" to "image/jpeg", "a.png" to "image/png", "a.gif" to "image/gif",
            "a.webp" to "image/webp", "a.heic" to "image/heic",
            "a.mp4" to "video/mp4", "a.mov" to "video/quicktime", "a.webm" to "video/webm",
            "a.mkv" to "video/x-matroska", "a.avi" to "video/x-msvideo",
            "a.mp3" to "audio/mpeg", "a.m4a" to "audio/x-m4a", "a.aac" to "audio/aac", "a.wav" to "audio/wav",
            "a.ogg" to "audio/ogg", "a.flac" to "audio/flac",
            "a.pdf" to "application/pdf", "a.doc" to "application/msword",
            "a.docx" to "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
            "a.xls" to "application/vnd.ms-excel",
            "a.xlsx" to "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
            "a.ppt" to "application/vnd.ms-powerpoint",
            "a.pptx" to "application/vnd.openxmlformats-officedocument.presentationml.presentation",
            "a.txt" to "text/plain", "a.csv" to "text/csv",
            "a.zip" to "application/zip", "a.rar" to "application/x-rar-compressed",
            "a.7z" to "application/x-7z-compressed", "a.gz" to "application/gzip", "a.tar" to "application/x-tar",
        ).forEach { (name, mime) -> assertEquals(name, mime, guessMimeFromName(name)) }
    }

    @Test
    fun unknownOrMissingExtension_isOctetStream() {
        assertEquals(OCTET_STREAM_MIME, guessMimeFromName("a.xyz"))
        assertEquals(OCTET_STREAM_MIME, guessMimeFromName("noext"))
        assertEquals(OCTET_STREAM_MIME, guessMimeFromName("trailingdot."))
        assertEquals(OCTET_STREAM_MIME, guessMimeFromName(".jpg".replace(".jpg", "")))
    }

    @Test
    fun resolveMime_prefersSpecificSystemTypeAndFallsBackOnOctetStream() {
        assertEquals("image/png", resolveMime("image/png", "x.bin"))
        assertEquals("application/pdf", resolveMime("application/octet-stream", "doc.PDF"))
        assertEquals("video/mp4", resolveMime(null, "clip.mp4"))
        assertEquals("video/mp4", resolveMime("  ", "clip.mp4"))
        assertEquals(OCTET_STREAM_MIME, resolveMime("application/octet-stream", "mystery.xyz"))
    }
}

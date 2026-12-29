package com.redcode.im.androidapp.feature.chat

import android.media.MediaPlayer
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

enum class AudioPlaybackPhase {
    Idle,
    Loading,
    Playing,
    Paused,
    Completed,
    Failed,
}

data class AudioPlaybackState(
    val phase: AudioPlaybackPhase = AudioPlaybackPhase.Idle,
    val localPath: String? = null,
    val message: String? = null,
) {
    val label: String
        get() =
        when (phase) {
            AudioPlaybackPhase.Idle -> AppText.string(R.string.not_playing)
            AudioPlaybackPhase.Loading -> AppText.string(R.string.loading)
            AudioPlaybackPhase.Playing -> AppText.string(R.string.g1_playing)
            AudioPlaybackPhase.Paused -> message ?: AppText.string(R.string.g1_paused)
            AudioPlaybackPhase.Completed -> AppText.string(R.string.g1_play_completed)
            AudioPlaybackPhase.Failed -> message ?: AppText.string(R.string.g1_play_failed)
        }

    val actionLabel: String
        get() =
        when (phase) {
            AudioPlaybackPhase.Playing -> AppText.string(R.string.g1_pause)
            AudioPlaybackPhase.Loading -> AppText.string(R.string.loading)
            AudioPlaybackPhase.Paused -> AppText.string(R.string.g1_resume)
            AudioPlaybackPhase.Completed -> AppText.string(R.string.g1_replay)
            else -> AppText.string(R.string.play)
        }
}

interface AudioPlaybackController {
    suspend fun play(localPath: String, onCompleted: () -> Unit)

    fun pause()

    fun stop()
}

object NoopAudioPlaybackController : AudioPlaybackController {
    override suspend fun play(localPath: String, onCompleted: () -> Unit) = Unit

    override fun pause() = Unit

    override fun stop() = Unit
}

class AndroidAudioPlaybackController : AudioPlaybackController {
    private var mediaPlayer: MediaPlayer? = null
    private var currentPath: String? = null
    private var paused = false

    override suspend fun play(localPath: String, onCompleted: () -> Unit) {
        withContext(Dispatchers.Main) {
            val existing = mediaPlayer
            if (existing != null && paused && currentPath == localPath) {
                existing.setOnCompletionListener { completedPlayer ->
                    if (mediaPlayer === completedPlayer) {
                        releasePlayer()
                        onCompleted()
                    }
                }
                existing.start()
                paused = false
                return@withContext
            }
            releasePlayer()
            var preparedRef: MediaPlayer? = null
            val player =
                try {
                    withContext(Dispatchers.IO) {
                        val prepared = MediaPlayer()
                        preparedRef = prepared
                        try {
                            prepared.setDataSource(localPath)
                            prepared.prepare()
                            prepared
                        } catch (error: Throwable) {
                            preparedRef = null
                            runCatching { prepared.release() }
                            throw error
                        }
                    }
                } catch (error: Throwable) {
                    // 若 prepare() 刚返回时协程被取消，withContext 会抛出 CancellationException 而丢失返回值。
                    preparedRef?.let { runCatching { it.release() } }
                    throw error
                }
            preparedRef = null
            try {
                player.setOnCompletionListener { completedPlayer ->
                    if (mediaPlayer === completedPlayer) {
                        releasePlayer()
                        onCompleted()
                    }
                }
                player.start()
                mediaPlayer = player
                currentPath = localPath
            } catch (error: Throwable) {
                player.release()
                throw error
            }
        }
    }

    override fun pause() {
        // MediaPlayer 处于 Error 状态时 isPlaying()/pause() 会抛 IllegalStateException，
        // 与视频播放同类的机型解码器失败路径，必须兜底避免主线程闪退
        runCatching {
            mediaPlayer?.takeIf { it.isPlaying }?.let {
                it.pause()
                paused = true
            }
        }
    }

    override fun stop() {
        releasePlayer()
    }

    private fun releasePlayer() {
        runCatching { mediaPlayer?.release() }
        mediaPlayer = null
        currentPath = null
        paused = false
    }
}

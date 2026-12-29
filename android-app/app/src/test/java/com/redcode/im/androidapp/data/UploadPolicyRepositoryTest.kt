package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.uploads.RemoteUploadPolicyRepository
import com.redcode.im.androidapp.data.uploads.UploadPolicy
import com.redcode.im.androidapp.data.uploads.UploadPolicyRemoteDataSource
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class UploadPolicyRepositoryTest {
    @Test
    fun remoteRepositoryCachesWithinTtlAndRefreshesAfter() =
        runTest {
            var now = 0L
            val dataSource = CountingPolicyDataSource()
            val repository =
                RemoteUploadPolicyRepository(
                    remoteDataSource = dataSource,
                    cacheTtlMs = 5_000L,
                    now = { now },
                )

            val first = repository.policy()
            val second = repository.policy()
            assertEquals(1, dataSource.calls)
            assertEquals(first, second)

            now = 6_000L
            repository.policy()
            assertEquals(2, dataSource.calls)
        }

    @Test
    fun defaultPolicyValidatesSizeAndMime() {
        val policy = UploadPolicy.default()

        assertNull(
            policy.validationError(
                partType = "image",
                mime = "image/png",
                sizeBytes = 1024L,
            ),
        )
        assertNotNull(
            policy.validationError(
                partType = "image",
                mime = "image/png",
                sizeBytes = 101L * 1024L * 1024L,
            ),
        )
        assertNotNull(
            policy.validationError(
                partType = "file",
                mime = "application/octet-stream",
                sizeBytes = 1024L,
            ),
        )
    }

    private class CountingPolicyDataSource : UploadPolicyRemoteDataSource {
        var calls = 0

        override suspend fun getUploadPolicy(): UploadPolicy {
            calls += 1
            return UploadPolicy.default()
        }
    }
}

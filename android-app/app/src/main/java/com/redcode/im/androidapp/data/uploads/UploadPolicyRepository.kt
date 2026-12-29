package com.redcode.im.androidapp.data.uploads

interface UploadPolicyRepository {
    suspend fun policy(): UploadPolicy
}

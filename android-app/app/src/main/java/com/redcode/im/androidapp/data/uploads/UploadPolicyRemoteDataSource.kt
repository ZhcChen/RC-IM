package com.redcode.im.androidapp.data.uploads

interface UploadPolicyRemoteDataSource {
    suspend fun getUploadPolicy(): UploadPolicy
}

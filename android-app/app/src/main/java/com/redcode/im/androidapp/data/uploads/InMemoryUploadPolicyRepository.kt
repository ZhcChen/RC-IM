package com.redcode.im.androidapp.data.uploads

class InMemoryUploadPolicyRepository(
    private var policy: UploadPolicy = UploadPolicy.default(),
) : UploadPolicyRepository {
    override suspend fun policy(): UploadPolicy = policy

    fun setPolicy(policy: UploadPolicy) {
        this.policy = policy
    }
}

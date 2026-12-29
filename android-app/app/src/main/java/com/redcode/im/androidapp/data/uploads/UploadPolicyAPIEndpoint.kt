package com.redcode.im.androidapp.data.uploads

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object UploadPolicyAPIEndpoint {
    fun get(): APIEndpoint = APIEndpoint(method = HTTPMethod.GET, path = "/system/upload-policy")
}

package com.redcode.im.androidapp.data.chat

class MessageSendFailure(val localMessageId: String, cause: Throwable) : Exception(cause.message, cause)

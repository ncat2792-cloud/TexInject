package com.vdl.kong520.bridge

import org.json.JSONObject

internal class NativeFailure(val code: String, message: String) : RuntimeException(message)

internal fun nativeData(response: String): JSONObject {
    val envelope = JSONObject(response)
    if (!envelope.getBoolean("ok")) {
        val error = envelope.getJSONObject("error")
        throw NativeFailure(error.getString("code"), error.getString("message"))
    }
    return envelope.getJSONObject("data")
}

package com.vdl.kong520.bridge

import java.nio.ByteBuffer

/** All Android-to-native calls are registered together in JNI_OnLoad. */
internal object Native {
    @JvmStatic external fun init(configJson: String): String
    @JvmStatic external fun query(id: String, what: String): String
    @JvmStatic external fun action(id: String, name: String, argsJson: String): String
    @JvmStatic external fun actionBinary(
        id: String, name: String, argsJson: String, input: ByteBuffer, output: Array<ByteBuffer?>
    ): String
}

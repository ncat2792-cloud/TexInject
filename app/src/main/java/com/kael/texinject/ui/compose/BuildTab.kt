/*
 * Copyright (C) 2026 Devout9527
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * 「建筑」页。
 *
 * 入口点。功能界面在 com.vdl.kong520.ui 下（无尽纹理那套）：
 * BuildImportPanel / BuildExportPanel / BuildProjectionPanel / PixelArtPanel。
 * 这里只负责把它们打开，不放任何功能逻辑。
 */
package com.kael.texinject.ui.compose

import android.app.Activity
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.vdl.kong520.ui.BuildExportPanel
import com.vdl.kong520.ui.BuildImportPanel
import com.vdl.kong520.ui.BuildProjectionPanel
import com.vdl.kong520.ui.PixelArtPanel
import java.io.File
import java.util.concurrent.Executor

private val BuildAccent = Color(0xFF0062FF)
private val BuildCard = Color(0x33FFFFFF)
private val BuildMuted = Color(0xFF8E8E93)

/** 一个入口。 */
private data class BuildEntry(
    val title: String,
    val desc: String,
    val open: (Activity, Executor, (String) -> Unit) -> Unit
)

private val ENTRIES = listOf(
    BuildEntry("导入建筑", "把结构文件铺到当前位置（.mcstructure / .bdx / .schematic / .litematic）") { act, worker, msg ->
        BuildImportPanel(act, worker, {}, msg).open().show()
    },
    BuildEntry("像素画导入", "把图片按方块逐格搭出来，可选宽度") { act, worker, msg ->
        PixelArtPanel(act, worker, {}, msg).open().show()
    },
    BuildEntry("投影 / 打印", "加载投影预览，按当前投影自动放置周围的方块") { act, worker, msg ->
        BuildProjectionPanel(act, worker, {}, msg).open().show()
    },
    BuildEntry("导出建筑", "把自己建的建筑导出成文件，保存到 build 目录") { act, worker, msg ->
        BuildExportPanel(act, worker, msg).open().show()
    }
)

@Composable
fun BuildTab(activity: Activity) {
    // 这些面板的构造函数需要一个 Executor（后台做解析）。
    val worker = remember {
        java.util.concurrent.Executors.newSingleThreadExecutor()
    }
    val message: (String) -> Unit = { text ->
        android.widget.Toast.makeText(activity.applicationContext, text, android.widget.Toast.LENGTH_SHORT).show()
    }
    // 无尽纹理的原生核心（建筑 / 投影 / 打印 / 导出全部走 com.vdl.kong520.bridge.Native）。
    // 懒初始化：第一次点任意入口时在 worker 线程初始化，成功后再打开面板。
    // 注意：ito 原本还要走 startup.authorize → Class.forName(游戏 Activity) → startup.prepare
    // 才会装签名 hook（buildingRpc / worlds / playerEnvironment 等）；只 initialize 不够。
    val ensureCore: (() -> Unit) -> Unit = remember {
        { then ->
            worker.execute {
                try {
                    android.util.Log.i("TexInject", "build: NativeHost.initialize 开始")
                    com.vdl.kong520.bridge.NativeHost.initialize(activity.applicationContext)
                    android.util.Log.i("TexInject", "build: NativeHost.initialize 完成")
                    try {
                        com.vdl.kong520.bridge.nativeData(
                            com.vdl.kong520.bridge.Native.action("startup", "authorize", "{}")
                        )
                        Class.forName("com.mojang.minecraftpe.MainActivity", true, activity.javaClass.classLoader)
                        com.vdl.kong520.bridge.nativeData(
                            com.vdl.kong520.bridge.Native.action("startup", "prepare", "{}")
                        )
                        android.util.Log.i("TexInject", "build: startup prepare 完成")
                    } catch (t: Throwable) {
                        android.util.Log.e("TexInject", "build: startup prepare 失败", t)
                    }
                    activity.runOnUiThread { then() }
                } catch (t: Throwable) {
                    android.util.Log.e("TexInject", "build: NativeHost.initialize 失败", t)
                    activity.runOnUiThread {
                        message("建筑核心初始化失败: ${t.javaClass.simpleName}: ${t.message}")
                    }
                }
            }
        }
    }

    Column(
        Modifier
            .fillMaxWidth()
            .verticalScroll(rememberScrollState())
    ) {
        Text(
            "建筑工具",
            fontSize = 13.sp,
            color = Color.White,
            fontWeight = FontWeight.Medium,
            modifier = Modifier.padding(bottom = 2.dp)
        )
        Text(
            "文件放在 files/netease/，点下面任意一项开始",
            fontSize = 10.sp,
            color = BuildMuted,
            modifier = Modifier.padding(bottom = 10.dp)
        )

        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            ENTRIES.forEach { entry ->
                Row(
                    Modifier
                        .fillMaxWidth()
                        .heightIn(min = 58.dp)
                        .clip(RoundedCornerShape(10.dp))
                        .background(BuildCard)
                        .clickable { ensureCore { entry.open(activity, worker, message) } }
                        .padding(horizontal = 12.dp, vertical = 10.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column(Modifier.weight(1f)) {
                        Text(entry.title, fontSize = 13.sp, color = Color.White)
                        Spacer(Modifier.height(3.dp))
                        Text(entry.desc, fontSize = 10.sp, color = BuildMuted)
                    }
                }
            }
        }

        Spacer(Modifier.height(10.dp))
        Box(
            Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(10.dp))
                .background(Color(0x14FFFFFF))
                .padding(10.dp)
        ) {
            Text(
                "提示：打印在「投影 / 打印」里，先加载投影再开启打印。",
                fontSize = 10.sp,
                color = BuildMuted
            )
        }
    }
}

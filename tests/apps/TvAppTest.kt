// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.nosferatuzodd7.orbislinktv.nova

import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import java.net.Socket

/**
 * The TV app's side of real_apps.py: OrbisLink TV's own [NovaClient] and [OkHttpTransport], told what to do line by line
 * over a connection to that script. Not a test of its own: it is put in OrbisLinkTV's nova module only for that run.
 */
@RunWith(RobolectricTestRunner::class)
class TvAppTest {
    @Test
    fun followsTheScript() = runBlocking {
        val store = FakeCredentialStore()
        val script = Socket("127.0.0.1", System.getenv("NOVA_REAL_APPS_SCRIPT")!!.toInt())
        val client = NovaClient(OkHttpTransport("ws://127.0.0.1:${System.getenv("NOVA_REAL_APPS_PORT")}/nova/v1"), store, "OrbisLink TV", ClientKind.TV)
        val lines = script.getInputStream().bufferedReader()
        while (true) {
            val words = (lines.readLine() ?: break).split(" ")
            val answer = try {
                "ok " + when (words[0]) {
                    "pair" -> { client.connect(); client.beginPairing(Scope.TV_DEFAULTS + Scope.NOTIFY_CONSOLE); "" }
                    "code" -> { client.completePairing(words[1]); store.load()!!.deviceId }
                    "login" -> { val hello = client.connect(); client.login(); hello.bridgeRelease }
                    "disk" -> "internal ${client.diskSpace("internal")!!.freeBytes}"
                    "notice" -> { client.sendNotice("Ready"); "" }
                    "gone" -> { withTimeout(10_000) { client.state.first { it !is NovaState.Ready } }; "" }
                    "forget" -> { // the credential is put back, so that it is NOVA that refuses it
                        val mine = store.load()!!
                        client.unpair()
                        check(store.load() == null)
                        store.save(mine)
                        ""
                    }
                    else -> error("unknown command ${words[0]}")
                }
            } catch (e: NovaException) {
                "error ${e.code} ${e.message}"
            } catch (e: Exception) {
                "error $e"
            }
            script.getOutputStream().write((answer.trim() + "\n").toByteArray())
        }
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// The PC app's side of real_apps.py: OrbisLink's own NovaLink and credential store, told what to do line by line.
// Each command answers one line, "ok …" or "error CODE …".
#include <iostream>
#include <sstream>
#include <string>

#include "orbislink/common/log.h"
#include "orbislink/nova/nova_link.h"

using namespace orbislink;

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    Logger::instance().setConsoleOutput(false);  // the answers are on stdout
    const NovaCredentialStore store(argv[1]);
    const auto port = static_cast<uint16_t>(std::stoi(argv[2]));
    const std::string host = "127.0.0.1", console = "simulated";
    NovaLink link;
    NovaSessionInfo session;
    const auto say = [](const NovaLinkResult& result, const std::string& what) {
        std::cout << (result.ok ? "ok " + what : "error " + result.code + " " + result.message) << std::endl;
    };
    for (std::string line, command, rest; std::getline(std::cin, line);) {
        std::istringstream words(line);
        words >> command >> rest;
        const NovaDeviceCredential known = store.load(console, host);
        if (command == "pair") {
            say(link.beginPairing(host, port, "OrbisLink", 5000, true), "");
        } else if (command == "code") {
            NovaDeviceCredential made;
            NovaLinkResult result = link.completePairing(rest, &made);
            made.consoleId = console;
            made.address = host;
            if (result.ok && !NovaCredentialStore(argv[1]).save(made)) result = NovaLinkResult();
            say(result, made.deviceId);
        } else if (command == "login") {
            const NovaLinkResult result = link.login(host, port, known, &session);
            say(result, session.bridgeVersion);
        } else if (command == "disk") {
            std::vector<NovaDisk> disks;
            const NovaLinkResult result = link.readDisks(host, port, known, session.identity, &disks);
            say(result, !disks.empty() && disks[0].state == NovaDisk::State::Space ? disks[0].name + " " + std::to_string(disks[0].freeBytes) : "nothing");
        } else if (command == "notice") {
            say(link.sendNotice(host, port, known, session.identity, NovaNotice::InstallFinished, false), "");
        } else {
            std::cout << "error UNKNOWN " << command << std::endl;
        }
    }
}

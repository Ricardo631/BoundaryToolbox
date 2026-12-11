# BRT Steam Link dependencies

The selected ConnectTool VPN/networking and Windows TUN source files are from
moeleak/connecttool-qt at 7a2d7aae95010a38badb6f6cc501a685601d9cfa (MIT;
see LICENSE). No Qt, QML, Boost, UI assets or audio code are linked.

Valve Steamworks headers/import libraries are build inputs, not included here.
steam_api64.dll and steamwebrtc64.dll require separate distribution rights.
Wintun (WireGuard LLC) is loaded dynamically; its binary distribution terms
are not the ConnectTool MIT license. Ship the applicable vendor notices with
any approved release. Using Boundary AppID 1364020 does not grant a license or redistribution rights.

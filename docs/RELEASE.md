# BRT 19.22.0 public preview

Steam Link now uses Boundary AppID 1364020 and requires a genuine Boundary license on the signed-in Steam account. Players using the old AppID 480 cannot see or join the new lobbies. All players must update together. Two-account Steam invites and end-to-end P2P gameplay have not been tested.

Build the Windows launcher and Steam Link from this tag. Package the pinned public live39 gameplay component and the new helper using tools/package-preview.ps1. The updater uses GitHub release metadata and the asset SHA-256 digest.

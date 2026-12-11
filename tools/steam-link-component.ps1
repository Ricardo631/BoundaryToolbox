$BoundaryAppId = '1364020'
$SteamLinkFiles = @('brt-steam-link.exe','steam_api64.dll','steamwebrtc64.dll','wintun.dll','steam_appid.txt','LICENSE','THIRD_PARTY_NOTICES.md')
function Assert-SteamComponent([string]$Directory) {
    foreach ($name in $SteamLinkFiles) {
        $path = Join-Path $Directory $name
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing Steam Link file: $name" }
        if ($name.EndsWith('.dll')) {
            $s = Get-AuthenticodeSignature -LiteralPath $path
            $publisher = if ($name -eq 'wintun.dll') { 'CN=WireGuard LLC,' } else { 'CN=Valve Corp.,' }
            if ($s.Status -ne 'Valid' -or !$s.SignerCertificate.Subject.StartsWith($publisher)) { throw "Unverified publisher: $name" }
        }
    }
    $id = (Get-Content -LiteralPath (Join-Path $Directory 'steam_appid.txt') -Raw).Trim()
    if ($id -cne $BoundaryAppId) { throw "Steam Link requires Boundary AppID $BoundaryAppId" }
}

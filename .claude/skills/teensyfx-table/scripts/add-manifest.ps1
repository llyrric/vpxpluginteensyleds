param([string]$Repo, [string[]]$Ids)
# Appends manifest entries for packs/<id>.ledfx.json, keeping the file's own formatting
$manifest = Join-Path $Repo 'packs\manifest.json'
$existing = (Get-Content -Raw $manifest | ConvertFrom-Json).packs.id
function Q([string]$s) { '"' + ($s -replace '\\', '\\' -replace '"', '\"') + '"' }
$entries = foreach ($id in $Ids) {
   if ($existing -contains $id) { Write-Output "skip (already listed): $id" | Out-Host; continue }
   $j = Get-Content -Raw (Join-Path $Repo "packs\$id.ledfx.json") | ConvertFrom-Json
   $roms = (@($j.match.roms) | Where-Object { $_ } | ForEach-Object { Q $_ }) -join ', '
   $tables = (@($j.match.tables) | Where-Object { $_ } | ForEach-Object { Q $_ }) -join ', '
   @(
      '    {'
      '      "id": ' + (Q $id) + ','
      '      "name": ' + (Q $j.name) + ','
      '      "file": ' + (Q "$id.ledfx.json") + ','
      '      "version": ' + (Q ([string]$j.version)) + ','
      '      "roms": [' + $roms + '],'
      '      "tables": [' + $tables + '],'
      '      "vps_ids": []'
      '    }'
   ) -join "`n"
}
if (-not $entries) { return }
$t = [IO.File]::ReadAllText($manifest)
$i = $t.LastIndexOf('    }')
$t = $t.Substring(0, $i + 5) + ",`n" + ($entries -join ",`n") + $t.Substring($i + 5)
[IO.File]::WriteAllText($manifest, $t)
(Get-Content -Raw $manifest | ConvertFrom-Json).packs | Format-Table id, version, file

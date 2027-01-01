# Runtime loads these files by name even if this deployment omitted the option.
'version.dll'
'chainloader.ini'
'mods/autohouse-dev/AutoHouse.dll'
foreach ($name in 'catalog','snapshot-policy','task-tracking','birth-enhancements','daily-cleanup',
        'daily-planning','management','night-observation','save-observation','expedition-pool') {
    "mods/autohouse-dev/$name.json"
}

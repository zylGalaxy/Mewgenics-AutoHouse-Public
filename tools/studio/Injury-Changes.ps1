# One display rule for Studio and the expedition picker.
function Format-RecentInjuryChange($member) {
    if($member.status -notin 'home','other_room'){return}
    $delta=$member.last_injury_change
    if(!$delta.changes.Count){return}
    $when=if($delta.from_day -eq $delta.day){"$($delta.day)"}else{"$($delta.from_day)→$($delta.day)"}
    $details=foreach($change in $delta.changes){
        $kind=if($change.to -eq 0){'恢复'}elseif($change.from -eq 0){'新增'}elseif($change.to -gt $change.from){'加重'}else{'减轻'}
        "$($change.name) $($change.from) → $($change.to)（$kind）"
    }
    "最近伤势变化（第 $when 日）$($details -join '、')"
}

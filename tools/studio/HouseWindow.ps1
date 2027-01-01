# Load loose XAML relative to the portable bundle, even when launched from another directory.
function New-HouseWindow([string]$Markup) {
    $context=[Windows.Markup.ParserContext]::new()
    $context.BaseUri=[Uri]::new("$PSScriptRoot\Studio.xaml")
    [Windows.Markup.XamlReader]::Parse($Markup,$context)
}

$roomNames=@{
    Attic='阁楼'; Floor1_Small='一楼小房'; Floor1_Large='一楼大房'
    Floor2_Small='二楼小房'; Floor2_Large='二楼大房'; AdventureBox='出征盒'; HousePipe='待送达'
}

# Exercise the same templates at the smallest supported client area.
function Assert-HouseLayout($Window, $Action, $Body) {
    $width=$Window.Width
    $height=$Window.Height
    try {
        $Window.Width=$Window.MinWidth
        $Window.Height=$Window.MinHeight
        $Window.UpdateLayout()
        $Window.Dispatcher.Invoke([action]{},[Windows.Threading.DispatcherPriority]::ApplicationIdle)
        $Window.UpdateLayout()
        if(!$Action.IsVisible -or $Action.ActualHeight -lt 24 -or $Action.ActualHeight -gt 60 -or
           !$Body.IsVisible -or $Body.ActualHeight -lt 64){
            throw "最小窗口布局异常 $($Window.Title) · $($Action.Name) $($Action.ActualHeight) · $($Body.Name) $($Body.ActualHeight)"
        }
    } finally {
        $Window.Width=$width
        $Window.Height=$height
        $Window.UpdateLayout()
    }
}

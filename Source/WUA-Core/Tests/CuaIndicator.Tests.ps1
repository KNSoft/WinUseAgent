# Pixel oracle for the visible, click-through control indicator. Run in an isolated interactive session.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Executable, [Parameter(Mandatory)][switch]$DisposableDesktop,
      [Parameter(Mandatory)][string]$ArtifactDirectory)
$ErrorActionPreference = 'Stop'
if (!$DisposableDesktop) { throw 'A disposable desktop is required' }
$exe = (Resolve-Path -LiteralPath $Executable).Path
$out = (New-Item -Type Directory -Force $ArtifactDirectory).FullName
$session = (Get-Process -Id $PID).SessionId
. (Join-Path $PSScriptRoot CuaTestClient.ps1)
Add-Type -ReferencedAssemblies System.Drawing,System.Windows.Forms -TypeDefinition @'
using System;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;
using System.Runtime.InteropServices;
public static class IndicatorOracle {
    public static readonly Color Field = Color.FromArgb(127,43,91), Stripe = Color.FromArgb(51,143,79);
    public static IntPtr Window, Other;
    public static Rectangle Bounds;
    static Form form;
    static Thread ui;
    static Exception failure;
    sealed class TransparentFixture : Form {
        protected override CreateParams CreateParams { get { var p=base.CreateParams; p.ExStyle |= 0x20; return p; } }
    }
    [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr ctx);
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] static extern IntPtr WindowFromPoint(Point p);
    [DllImport("user32",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p,IntPtr after,string cls,string name);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32")] static extern bool GetWindowDisplayAffinity(IntPtr w,out uint affinity);
    [DllImport("user32",EntryPoint="GetWindowLongW")] static extern int GetStyle(IntPtr w,int index);
    public static void Start() {
        var ready = new ManualResetEvent(false);
        ui = new Thread(delegate() {
            try {
                SetThreadDpiAwarenessContext(new IntPtr(-4));
                Bounds=Screen.PrimaryScreen.Bounds;
                using(form=new Form { Text="WUA pixel field", FormBorderStyle=FormBorderStyle.None,
                        StartPosition=FormStartPosition.Manual, Bounds=Bounds, TopMost=true, BackColor=Field, AutoScaleMode=AutoScaleMode.None })
                using(var other=new TransparentFixture { Text="WUA foreign transparent fixture", FormBorderStyle=FormBorderStyle.None,
                        StartPosition=FormStartPosition.Manual, Bounds=new Rectangle(Bounds.Left+60,Bounds.Top+60,100,80),
                        Opacity=0.96, BackColor=Color.Yellow, TopMost=true, ShowInTaskbar=false }) {
                    form.Paint += delegate(object sender,PaintEventArgs e) {
                        using(var brush=new SolidBrush(Stripe)) e.Graphics.FillRectangle(brush,0,Bounds.Height/2,Bounds.Width,Bounds.Height);
                    };
                    form.Shown += delegate {
                        Window=form.Handle; other.Show(form); Other=other.Handle;
                        form.Activate(); form.Refresh(); other.Refresh(); ready.Set();
                    };
                    Application.Run(form);
                }
            } catch(Exception e) { failure=e; ready.Set(); }
        });
        ui.SetApartmentState(ApartmentState.STA); ui.IsBackground=true; ui.Start();
        if(!ready.WaitOne(5000))throw new Exception("Pixel fixture did not start");
        if(failure!=null)throw failure; ready.Dispose();
    }
    public static void Close() { if(form!=null && !form.IsDisposed)form.BeginInvoke(new Action(form.Close)); ui.Join(3000); }
    public static int CheckWindows() {
        IntPtr w=IntPtr.Zero; int count=0;
        while((w=FindWindowEx(IntPtr.Zero,w,"WuaControlIndicator",null))!=IntPtr.Zero) {
            if(!IsWindowVisible(w))continue;
            uint affinity; const int required=0x080800a8;
            if(!GetWindowDisplayAffinity(w,out affinity) || affinity!=17 || (GetStyle(w,-20)&required)!=required)
                throw new Exception("Indicator missing display exclusion or input transparency");
            ++count;
        }
        return count;
    }
    public static bool Hit(int x,int y) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try { return WindowFromPoint(new Point(Bounds.Left+x, Bounds.Top+y))==Window; }
        finally { SetThreadDpiAwarenessContext(old); }
    }
    public static string Hex(IntPtr w) {return w.ToInt64().ToString("X8");}
    public static void CheckPixels(string file,string baseline,IntPtr target,bool checkOther) {
        var frame=CuaBounds(target);
        using(var bmp=new Bitmap(file))
        using(var before=new Bitmap(baseline)) {
            int width=Bounds.Width,height=Bounds.Height,m=width/2,n=height/2;
            foreach(var p in new[]{new Point(m,2),new Point(m,15),new Point(m-48,22),new Point(240,height-3),
                                   new Point(2,n+73),new Point(width-3,n-73),new Point(32,n+73),
                                   new Point(width-33,n-73),new Point(m-190,36),new Point(m,n+51)}) {
                int x=Bounds.Left+p.X-frame.X,y=Bounds.Top+p.Y-frame.Y;
                var expected=before.GetPixel(x,y);
                if(expected.R==0 && expected.G==0 && expected.B==0)throw new Exception("Invalid black baseline at "+p);
                var actual=bmp.GetPixel(x,y);
                if(expected.ToArgb()!=actual.ToArgb())throw new Exception(file+" at "+p+": "+actual+" expected "+expected);
            }
            if(checkOther) {
                var c=bmp.GetPixel(Bounds.Left+80-frame.X,Bounds.Top+80-frame.Y);
                if(c.R<220 || c.G<220 || c.B>40)throw new Exception("Unrelated transparent window missing: "+c);
            }
        }
    }
    static Point CuaBounds(IntPtr w) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try { return w==IntPtr.Zero ? SystemInformation.VirtualScreen.Location : Bounds.Location; }
        finally { SetThreadDpiAwarenessContext(old); }
    }
}
'@
function Call { (& $exe @args) | ConvertFrom-Json }
function Check([bool]$ok, [string]$label) { if (!$ok) { throw "FAIL: $label" }; "PASS: $label" }
function Capture([string]$backend, [bool]$window, [switch]$Baseline) {
    $target = if ($window) { [IndicatorOracle]::Window } else { [IntPtr]::Zero }
    $reference = Join-Path $out "$backend-$window-before.png"
    $png = if ($Baseline) { $reference } else { Join-Path $out "$backend-$window.png" }
    $wire = @{method='inspect';params=@{handle=[IndicatorOracle]::Hex($target);backend=$backend;uia=$false;outfile=$png}}
    $r = Invoke-CuaTestRpc $exe $session ($wire | ConvertTo-Json -Compress) | ConvertFrom-Json
    if (!$r.ok) { throw "$backend capture: $($r.details)" }
    if ($Baseline) { return }
    [IndicatorOracle]::CheckPixels($png,$reference,$target, (!$window -or $backend -eq 'gdi'))
    "PASS: $backend window=$window captures the field under all four edges and the Esc hint"
}
try {
    $null = Call CUA ControlEnd
    [IndicatorOracle]::Start()
    $before = (Call CUA Inspect).result
    Check ($before -and [IndicatorOracle]::CheckWindows() -eq 0) 'Read-only inspection does not display the indicator'
    foreach ($backend in 'wgc','gdi') { foreach ($window in $false,$true) { Capture $backend $window -Baseline } }
    $focus = [IndicatorOracle]::GetForegroundWindow()
    $begin = Call CUA ControlBegin
    Check ($begin.result.state -eq 'active' -and [IndicatorOracle]::CheckWindows() -eq 5*[Windows.Forms.Screen]::AllScreens.Length) 'Every display has four capture-excluded edges and an Esc hint'
    Check ($focus -eq [IndicatorOracle]::GetForegroundWindow() -and [IndicatorOracle]::Hit(2,220) -and
        [IndicatorOracle]::Hit([int]([IndicatorOracle]::Bounds.Width/2),15)) 'Neither the border nor the hint takes focus or receives mouse hits'
    $desk = (Call CUA Inspect).result
    Check ($desk.windows.class -notcontains 'WuaControlIndicator' -and
        $desk.windows.window_handle -contains [IndicatorOracle]::Hex([IndicatorOracle]::Other)) 'Inspect omits only its own indicator HWNDs'
    foreach ($backend in 'wgc','gdi') { foreach ($window in $false,$true) { Capture $backend $window } }
    Check ((Call CUA ControlEnd).result.state -eq 'ready' -and [IndicatorOracle]::CheckWindows() -eq 0) 'ControlEnd removes all indicator windows'
} finally {
    $null = Call CUA ControlEnd
    [IndicatorOracle]::Close()
}

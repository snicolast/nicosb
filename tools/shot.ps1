param([string]$out, [int]$hwnd = 0)
# Screenshot of the whole virtual screen, or of one window when -hwnd is given.
# The game's window is small, so capturing only its rectangle is what makes the
# pixels readable later (and it is what we will diff against our own renderer).
Add-Type -AssemblyName System.Windows.Forms,System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public struct RECT { public int Left, Top, Right, Bottom; }
public class Win32 {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
"@
if ($hwnd -ne 0 -and [Win32]::IsWindowVisible([IntPtr]$hwnd)) {
  [void][Win32]::SetForegroundWindow([IntPtr]$hwnd)
  Start-Sleep -Milliseconds 120
  $r = New-Object RECT
  if ([Win32]::GetWindowRect([IntPtr]$hwnd, [ref]$r)) {
    $w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
    if ($w -gt 8 -and $h -gt 8) {
      $bmp = New-Object System.Drawing.Bitmap($w, $h)
      $g = [System.Drawing.Graphics]::FromImage($bmp)
      $g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
      $bmp.Save($out)
      exit 0
    }
  }
}
$b = [System.Windows.Forms.SystemInformation]::VirtualScreen
$bmp = New-Object System.Drawing.Bitmap($b.Width, $b.Height)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $bmp.Size)
$bmp.Save($out)

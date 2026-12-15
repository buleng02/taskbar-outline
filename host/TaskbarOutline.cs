// TaskbarOutline - standalone host for the taskbar text outline / plate mod.
// Injects TaskbarOutline.Mod.dll into explorer.exe, keeps it injected across
// shell restarts, and provides a small settings UI. No external mod platform required.

using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

namespace TaskbarOutline
{
    internal static class Native
    {
        internal const uint ProcessAccess = 0x0002 | 0x0008 | 0x0010 | 0x0020 | 0x0400;
        internal const uint MemCommitReserve = 0x3000;
        internal const uint PageReadWrite = 0x04;
        internal const uint MemRelease = 0x8000;

        internal const string SettingsKey = @"Software\TaskbarOutline\Settings";
        internal const string RootKey = @"Software\TaskbarOutline";
        internal const string SettingsEventName = @"Local\TaskbarOutline.SettingsChanged";

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern IntPtr OpenProcess(uint access, bool inherit, int pid);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern IntPtr VirtualAllocEx(IntPtr process, IntPtr address, UIntPtr size,
            uint type, uint protect);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool VirtualFreeEx(IntPtr process, IntPtr address, UIntPtr size,
            uint type);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool WriteProcessMemory(IntPtr process, IntPtr address, byte[] buffer,
            UIntPtr size, out UIntPtr written);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern IntPtr CreateRemoteThread(IntPtr process, IntPtr attributes,
            UIntPtr stackSize, IntPtr startAddress, IntPtr parameter, uint flags, out uint threadId);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool CloseHandle(IntPtr handle);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        internal static extern IntPtr GetModuleHandle(string name);

        [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
        internal static extern IntPtr GetProcAddress(IntPtr module, string name);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern IntPtr FindWindow(string className, string windowName);

        [DllImport("user32.dll")]
        internal static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);

        [DllImport("user32.dll")]
        internal static extern bool DestroyIcon(IntPtr icon);
    }

    internal sealed class Settings
    {
        public bool TextOutline = true;
        public int OutlineThickness = 1;
        public int OutlineOpacity = 100;
        public bool AutoColor = true;
        public string OutlineColor = "#000000";
        public bool LeftIconPlate = false;
        public bool RightIconPlate = true;
        public int PlateOpacity = 45;
        public int PlateRadius = 6;
        public string PlateColor = "#000000";
        public bool OutlineLabels = true;
        public bool OutlineClock = true;
        public bool OutlineTray = true;
        public bool OutlineSearch = true;
        public bool AutoBootstrap = true;
        public bool AutoStart = true;

        public static Settings Load()
        {
            var settings = new Settings();
            using (RegistryKey key = Registry.CurrentUser.OpenSubKey(Native.SettingsKey))
            {
                if (key != null)
                {
                    settings.TextOutline = ReadInt(key, "TextOutline", 1) != 0;
                    settings.OutlineThickness = ReadInt(key, "OutlineThickness", 1);
                    settings.OutlineOpacity = ReadInt(key, "OutlineOpacity", 100);
                    settings.AutoColor = ReadInt(key, "AutoColor", 1) != 0;
                    settings.OutlineColor = ReadString(key, "OutlineColor", "#000000");
                    settings.LeftIconPlate = ReadInt(key, "LeftIconPlate", 0) != 0;
                    settings.RightIconPlate = ReadInt(key, "IconPlate", 1) != 0;
                    settings.PlateOpacity = ReadInt(key, "PlateOpacity", 45);
                    settings.PlateRadius = ReadInt(key, "PlateRadius", 6);
                    settings.PlateColor = ReadString(key, "PlateColor", "#000000");
                    settings.OutlineLabels = ReadInt(key, "OutlineLabels", 1) != 0;
                    settings.OutlineClock = ReadInt(key, "OutlineClock", 1) != 0;
                    settings.OutlineTray = ReadInt(key, "OutlineTray", 1) != 0;
                    settings.OutlineSearch = ReadInt(key, "OutlineSearch", 1) != 0;
                    settings.AutoBootstrap = ReadInt(key, "AutoBootstrap", 1) != 0;
                }
            }
            using (RegistryKey root = Registry.CurrentUser.OpenSubKey(Native.RootKey))
            {
                if (root != null) settings.AutoStart = ReadInt(root, "AutoStart", 1) != 0;
            }
            return settings;
        }

        public void Save()
        {
            using (RegistryKey key = Registry.CurrentUser.CreateSubKey(Native.SettingsKey))
            {
                key.SetValue("TextOutline", TextOutline ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("OutlineThickness", Clamp(OutlineThickness, 1, 4), RegistryValueKind.DWord);
                key.SetValue("OutlineOpacity", Clamp(OutlineOpacity, 0, 100), RegistryValueKind.DWord);
                key.SetValue("AutoColor", AutoColor ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("OutlineColor", OutlineColor, RegistryValueKind.String);
                key.SetValue("LeftIconPlate", LeftIconPlate ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("IconPlate", RightIconPlate ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("PlateOpacity", Clamp(PlateOpacity, 0, 100), RegistryValueKind.DWord);
                key.SetValue("PlateRadius", Clamp(PlateRadius, 0, 24), RegistryValueKind.DWord);
                key.SetValue("PlateColor", PlateColor, RegistryValueKind.String);
                key.SetValue("OutlineLabels", OutlineLabels ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("OutlineClock", OutlineClock ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("OutlineTray", OutlineTray ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("OutlineSearch", OutlineSearch ? 1 : 0, RegistryValueKind.DWord);
                key.SetValue("AutoBootstrap", AutoBootstrap ? 1 : 0, RegistryValueKind.DWord);
            }
            using (RegistryKey root = Registry.CurrentUser.CreateSubKey(Native.RootKey))
            {
                root.SetValue("AutoStart", AutoStart ? 1 : 0, RegistryValueKind.DWord);
            }
        }

        private static int Clamp(int value, int low, int high)
        {
            if (value < low) return low;
            if (value > high) return high;
            return value;
        }

        private static int ReadInt(RegistryKey key, string name, int fallback)
        {
            object value = key.GetValue(name);
            if (value == null) return fallback;
            try { return Convert.ToInt32(value); }
            catch { return fallback; }
        }

        private static string ReadString(RegistryKey key, string name, string fallback)
        {
            object value = key.GetValue(name);
            return value == null ? fallback : Convert.ToString(value);
        }
    }

    internal sealed class Injector
    {
        public string DllPath { get; private set; }

        public Injector(string dllPath)
        {
            DllPath = dllPath;
        }

        public string ModuleName
        {
            get { return Path.GetFileName(DllPath); }
        }

        public bool IsLoaded(int pid)
        {
            try
            {
                using (Process process = Process.GetProcessById(pid))
                {
                    foreach (ProcessModule module in process.Modules)
                    {
                        if (string.Equals(module.ModuleName, ModuleName,
                                StringComparison.OrdinalIgnoreCase))
                        {
                            return true;
                        }
                    }
                }
            }
            catch
            {
                // Access denied or the process went away: treat as not loaded.
            }
            return false;
        }

        public bool HasTaskbarModule(int pid)
        {
            try
            {
                using (Process process = Process.GetProcessById(pid))
                {
                    foreach (ProcessModule module in process.Modules)
                    {
                        string name = module.ModuleName;
                        if (string.Equals(name, "Taskbar.View.dll", StringComparison.OrdinalIgnoreCase) ||
                            string.Equals(name, "ExplorerExtensions.dll", StringComparison.OrdinalIgnoreCase))
                        {
                            return true;
                        }
                    }
                }
            }
            catch
            {
            }
            return false;
        }

        public string Inject(int pid)
        {
            IntPtr process = Native.OpenProcess(Native.ProcessAccess, false, pid);
            if (process == IntPtr.Zero)
            {
                return "OpenProcess failed: " + Marshal.GetLastWin32Error();
            }

            try
            {
                byte[] pathBytes = Encoding.Unicode.GetBytes(DllPath + "\0");
                IntPtr remote = Native.VirtualAllocEx(process, IntPtr.Zero,
                    (UIntPtr)pathBytes.Length, Native.MemCommitReserve, Native.PageReadWrite);
                if (remote == IntPtr.Zero)
                {
                    return "VirtualAllocEx failed: " + Marshal.GetLastWin32Error();
                }

                try
                {
                    UIntPtr written;
                    if (!Native.WriteProcessMemory(process, remote, pathBytes,
                            (UIntPtr)pathBytes.Length, out written))
                    {
                        return "WriteProcessMemory failed: " + Marshal.GetLastWin32Error();
                    }

                    IntPtr loadLibrary = Native.GetProcAddress(
                        Native.GetModuleHandle("kernel32.dll"), "LoadLibraryW");
                    if (loadLibrary == IntPtr.Zero)
                    {
                        return "LoadLibraryW not found";
                    }

                    uint threadId;
                    IntPtr thread = Native.CreateRemoteThread(process, IntPtr.Zero, UIntPtr.Zero,
                        loadLibrary, remote, 0, out threadId);
                    if (thread == IntPtr.Zero)
                    {
                        return "CreateRemoteThread failed: " + Marshal.GetLastWin32Error();
                    }

                    try
                    {
                        uint wait = Native.WaitForSingleObject(thread, 15000);
                        if (wait != 0)
                        {
                            return "remote LoadLibraryW did not finish in time";
                        }
                    }
                    finally
                    {
                        Native.CloseHandle(thread);
                    }
                }
                finally
                {
                    Native.VirtualFreeEx(process, remote, UIntPtr.Zero, Native.MemRelease);
                }
            }
            finally
            {
                Native.CloseHandle(process);
            }
            return "ok";
        }

        public static void SignalSettingsChanged()
        {
            try
            {
                using (EventWaitHandle handle = EventWaitHandle.OpenExisting(Native.SettingsEventName))
                {
                    handle.Set();
                }
            }
            catch
            {
            }
        }

        public static void RestartExplorer()
        {
            int pid = FindExplorerPid();
            if (pid != 0)
            {
                try
                {
                    using (Process process = Process.GetProcessById(pid)) process.Kill();
                }
                catch
                {
                }
            }
            Thread.Sleep(1500);
            try { Process.Start("explorer.exe"); }
            catch { }
        }

        // Locates the shell process. The taskbar window belongs to explorer.exe,
        // which works even in environments where process enumeration is restricted.
        public static int FindExplorerPid()
        {
            IntPtr taskbar = Native.FindWindow("Shell_TrayWnd", null);
            if (taskbar != IntPtr.Zero)
            {
                uint pid;
                Native.GetWindowThreadProcessId(taskbar, out pid);
                if (pid != 0) return (int)pid;
            }

            IntPtr secondary = Native.FindWindow("Shell_SecondaryTrayWnd", null);
            if (secondary != IntPtr.Zero)
            {
                uint pid;
                Native.GetWindowThreadProcessId(secondary, out pid);
                if (pid != 0) return (int)pid;
            }

            try
            {
                Process[] processes = Process.GetProcessesByName("explorer");
                if (processes.Length > 0)
                {
                    int pid = processes[0].Id;
                    foreach (Process process in processes) process.Dispose();
                    return pid;
                }
            }
            catch
            {
            }
            return 0;
        }
    }

    internal sealed class SettingsForm : Form
    {
        private readonly CheckBox _textOutline = new CheckBox();
        private readonly NumericUpDown _thickness = new NumericUpDown();
        private readonly NumericUpDown _outlineOpacity = new NumericUpDown();
        private readonly CheckBox _autoColor = new CheckBox();
        private readonly TextBox _outlineColor = new TextBox();
        private readonly CheckBox _leftPlate = new CheckBox();
        private readonly CheckBox _rightPlate = new CheckBox();
        private readonly NumericUpDown _plateOpacity = new NumericUpDown();
        private readonly NumericUpDown _plateRadius = new NumericUpDown();
        private readonly TextBox _plateColor = new TextBox();
        private readonly CheckBox _labels = new CheckBox();
        private readonly CheckBox _clock = new CheckBox();
        private readonly CheckBox _tray = new CheckBox();
        private readonly CheckBox _search = new CheckBox();
        private readonly CheckBox _autoStart = new CheckBox();
        private readonly CheckBox _autoBootstrap = new CheckBox();

        public Settings Result { get; private set; }

        public SettingsForm(Settings current)
        {
            Text = "Taskbar Outline 设置";
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            MinimizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            ClientSize = new Size(560, 480);
            Font = new Font("Microsoft YaHei UI", 9f);

            var textGroup = new GroupBox();
            textGroup.Text = "文字描边";
            textGroup.SetBounds(14, 10, 532, 92);
            Controls.Add(textGroup);

            _textOutline.Text = "启用文字描边";
            _textOutline.SetBounds(16, 24, 150, 22);
            textGroup.Controls.Add(_textOutline);

            var thicknessLabel = new Label();
            thicknessLabel.Text = "粗细";
            thicknessLabel.SetBounds(180, 26, 40, 20);
            textGroup.Controls.Add(thicknessLabel);

            _thickness.SetBounds(220, 23, 60, 24);
            _thickness.Minimum = 1;
            _thickness.Maximum = 4;
            textGroup.Controls.Add(_thickness);

            var outlineOpacityLabel = new Label();
            outlineOpacityLabel.Text = "不透明度";
            outlineOpacityLabel.SetBounds(300, 26, 60, 20);
            textGroup.Controls.Add(outlineOpacityLabel);

            _outlineOpacity.SetBounds(364, 23, 60, 24);
            _outlineOpacity.Minimum = 0;
            _outlineOpacity.Maximum = 100;
            textGroup.Controls.Add(_outlineOpacity);

            _autoColor.Text = "自动选择对比色";
            _autoColor.SetBounds(16, 54, 150, 22);
            textGroup.Controls.Add(_autoColor);

            var outlineColorLabel = new Label();
            outlineColorLabel.Text = "描边颜色";
            outlineColorLabel.SetBounds(180, 56, 60, 20);
            textGroup.Controls.Add(outlineColorLabel);

            _outlineColor.SetBounds(244, 53, 110, 24);
            textGroup.Controls.Add(_outlineColor);

            var plateGroup = new GroupBox();
            plateGroup.Text = "图标衬底";
            plateGroup.SetBounds(14, 110, 532, 118);
            Controls.Add(plateGroup);

            _leftPlate.Text = "左侧任务栏图标衬底";
            _leftPlate.SetBounds(16, 24, 190, 22);
            plateGroup.Controls.Add(_leftPlate);

            _rightPlate.Text = "右侧托盘衬底";
            _rightPlate.SetBounds(220, 24, 150, 22);
            plateGroup.Controls.Add(_rightPlate);

            var plateOpacityLabel = new Label();
            plateOpacityLabel.Text = "衬底不透明度";
            plateOpacityLabel.SetBounds(16, 56, 90, 20);
            plateGroup.Controls.Add(plateOpacityLabel);

            _plateOpacity.SetBounds(110, 53, 60, 24);
            _plateOpacity.Minimum = 0;
            _plateOpacity.Maximum = 100;
            plateGroup.Controls.Add(_plateOpacity);

            var radiusLabel = new Label();
            radiusLabel.Text = "圆角";
            radiusLabel.SetBounds(190, 56, 40, 20);
            plateGroup.Controls.Add(radiusLabel);

            _plateRadius.SetBounds(230, 53, 60, 24);
            _plateRadius.Minimum = 0;
            _plateRadius.Maximum = 24;
            plateGroup.Controls.Add(_plateRadius);

            var plateColorLabel = new Label();
            plateColorLabel.Text = "衬底颜色";
            plateColorLabel.SetBounds(310, 56, 60, 20);
            plateGroup.Controls.Add(plateColorLabel);

            _plateColor.SetBounds(374, 53, 110, 24);
            plateGroup.Controls.Add(_plateColor);

            var hint = new Label();
            hint.Text = "左侧衬底关闭时，图标背景/高亮完全交给 Windows 原生绘制。";
            hint.ForeColor = Color.DimGray;
            hint.SetBounds(16, 86, 500, 20);
            plateGroup.Controls.Add(hint);

            var scopeGroup = new GroupBox();
            scopeGroup.Text = "文字范围";
            scopeGroup.SetBounds(14, 236, 532, 62);
            Controls.Add(scopeGroup);

            _labels.Text = "按钮标签";
            _labels.SetBounds(16, 24, 90, 22);
            scopeGroup.Controls.Add(_labels);

            _clock.Text = "时钟日期";
            _clock.SetBounds(112, 24, 90, 22);
            scopeGroup.Controls.Add(_clock);

            _tray.Text = "托盘文字";
            _tray.SetBounds(208, 24, 90, 22);
            scopeGroup.Controls.Add(_tray);

            _search.Text = "搜索框";
            _search.SetBounds(304, 24, 90, 22);
            scopeGroup.Controls.Add(_search);

            var programGroup = new GroupBox();
            programGroup.Text = "程序";
            programGroup.SetBounds(14, 306, 532, 92);
            Controls.Add(programGroup);

            _autoStart.Text = "开机自动启动";
            _autoStart.SetBounds(16, 24, 160, 22);
            programGroup.Controls.Add(_autoStart);

            _autoBootstrap.Text = "启动时自动生效（会轻推一下鼠标到任务栏边缘）";
            _autoBootstrap.SetBounds(16, 52, 420, 22);
            programGroup.Controls.Add(_autoBootstrap);

            var okButton = new Button();
            okButton.Text = "保存并应用";
            okButton.DialogResult = DialogResult.OK;
            okButton.SetBounds(330, 428, 110, 32);
            Controls.Add(okButton);

            var cancelButton = new Button();
            cancelButton.Text = "取消";
            cancelButton.DialogResult = DialogResult.Cancel;
            cancelButton.SetBounds(450, 428, 90, 32);
            Controls.Add(cancelButton);

            AcceptButton = okButton;
            CancelButton = cancelButton;

            Apply(current);
        }

        private void Apply(Settings settings)
        {
            _textOutline.Checked = settings.TextOutline;
            _thickness.Value = Clamp(settings.OutlineThickness, 1, 4);
            _outlineOpacity.Value = Clamp(settings.OutlineOpacity, 0, 100);
            _autoColor.Checked = settings.AutoColor;
            _outlineColor.Text = settings.OutlineColor;
            _leftPlate.Checked = settings.LeftIconPlate;
            _rightPlate.Checked = settings.RightIconPlate;
            _plateOpacity.Value = Clamp(settings.PlateOpacity, 0, 100);
            _plateRadius.Value = Clamp(settings.PlateRadius, 0, 24);
            _plateColor.Text = settings.PlateColor;
            _labels.Checked = settings.OutlineLabels;
            _clock.Checked = settings.OutlineClock;
            _tray.Checked = settings.OutlineTray;
            _search.Checked = settings.OutlineSearch;
            _autoStart.Checked = settings.AutoStart;
            _autoBootstrap.Checked = settings.AutoBootstrap;
        }

        private static decimal Clamp(int value, int low, int high)
        {
            if (value < low) return low;
            if (value > high) return high;
            return value;
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            base.OnFormClosing(e);
            if (DialogResult != DialogResult.OK) return;
            var result = new Settings();
            result.TextOutline = _textOutline.Checked;
            result.OutlineThickness = (int)_thickness.Value;
            result.OutlineOpacity = (int)_outlineOpacity.Value;
            result.AutoColor = _autoColor.Checked;
            result.OutlineColor = _outlineColor.Text.Trim();
            result.LeftIconPlate = _leftPlate.Checked;
            result.RightIconPlate = _rightPlate.Checked;
            result.PlateOpacity = (int)_plateOpacity.Value;
            result.PlateRadius = (int)_plateRadius.Value;
            result.PlateColor = _plateColor.Text.Trim();
            result.OutlineLabels = _labels.Checked;
            result.OutlineClock = _clock.Checked;
            result.OutlineTray = _tray.Checked;
            result.OutlineSearch = _search.Checked;
            result.AutoStart = _autoStart.Checked;
            result.AutoBootstrap = _autoBootstrap.Checked;
            Result = result;
        }
    }

    internal sealed class TrayApp : ApplicationContext
    {
        private readonly Injector _injector;
        private readonly NotifyIcon _tray;
        private readonly System.Windows.Forms.Timer _watch;
        private readonly string _logPath;
        private readonly ToolStripMenuItem _pauseItem;
        private bool _paused;
        private int _lastPid;
        private DateTime _lastInject = DateTime.MinValue;
        private int _recentRestarts;
        private int _pollCount = 0;
        private bool _trayFailed;
        private bool _pendingTrayWarning;
        private int _lastInjectedPid;
        private DateTime _lastAttempt = DateTime.MinValue;
        private DateTime _pidFirstSeen = DateTime.UtcNow;

        public TrayApp(string dllPath)
        {
            _injector = new Injector(dllPath);
            _logPath = Path.Combine(Program.LogDirectory(), "host.log");

            var menu = new ContextMenuStrip();
            _pauseItem = new ToolStripMenuItem("暂停注入", null, delegate { TogglePause(); });
            menu.Items.Add(_pauseItem);
            menu.Items.Add(new ToolStripMenuItem("设置...", null, delegate { ShowSettings(); }));
            menu.Items.Add(new ToolStripMenuItem("立即注入到任务栏", null, delegate { ForceInject(); }));
            menu.Items.Add(new ToolStripMenuItem("重启任务栏", null, delegate { RestartTaskbar(); }));
            menu.Items.Add(new ToolStripMenuItem("打开日志", null, delegate { OpenLog(); }));
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add(new ToolStripMenuItem("卸载...", null, delegate { Uninstall(); }));
            menu.Items.Add(new ToolStripMenuItem("退出", null, delegate { ExitApp(); }));

            _tray = new NotifyIcon();
            _tray.Icon = BuildIcon();
            _tray.Text = "Taskbar Outline";
            _tray.Visible = true;
            _tray.ContextMenuStrip = menu;
            _tray.DoubleClick += delegate { ShowSettings(); };

            _watch = new System.Windows.Forms.Timer();
            _watch.Interval = 1200;
            _watch.Tick += delegate { Poll(); };
            _watch.Start();

            Log("host started, dll=" + dllPath);
            var verify = new Thread(VerifyTrayIcon);
            verify.IsBackground = true;
            verify.Start();
        }

        private static Icon BuildIcon()
        {
            var bitmap = new Bitmap(32, 32);
            using (Graphics graphics = Graphics.FromImage(bitmap))
            {
                graphics.SmoothingMode = SmoothingMode.AntiAlias;
                graphics.Clear(Color.Transparent);
                using (var brush = new SolidBrush(Color.FromArgb(235, 30, 120, 220)))
                {
                    graphics.FillEllipse(brush, 2, 2, 28, 28);
                }
                using (var pen = new Pen(Color.White, 3f))
                {
                    graphics.DrawRectangle(pen, 9, 9, 14, 14);
                }
            }
            // Clone before releasing the temporary HICON, otherwise the icon
            // handle can die with the bitmap and the shell shows nothing.
            IntPtr handle = bitmap.GetHicon();
            try
            {
                using (Icon temporary = Icon.FromHandle(handle))
                {
                    return (Icon)temporary.Clone();
                }
            }
            finally
            {
                Native.DestroyIcon(handle);
                bitmap.Dispose();
            }
        }

        // Waits for the shell to record our notification icon, then asks Windows
        // to keep it in the visible tray instead of the hidden overflow area.
        // If the shell never records it, the tray itself is in a bad state, so we
        // surface the settings window rather than failing silently.
        private void VerifyTrayIcon()
        {
            try
            {
                for (int attempt = 0; attempt < 12; attempt++)
                {
                    Thread.Sleep(500);
                    string key = FindNotifyIconKey();
                    if (key == null) continue;

                    using (RegistryKey entry = Registry.CurrentUser.OpenSubKey(
                        @"Control Panel\NotifyIconSettings\" + key, true))
                    {
                        if (entry != null && !Equals(entry.GetValue("IsPromoted"), 1))
                        {
                            entry.SetValue("IsPromoted", 1, RegistryValueKind.DWord);
                        }
                    }
                    Log("tray icon registered");
                    return;
                }

                Log("tray icon registration failed: the shell refused new icons");
                _trayFailed = true;
                _pendingTrayWarning = true;
            }
            catch (Exception error)
            {
                Program.Trace("tray verify error: " + error.Message);
            }
        }

        private static string FindNotifyIconKey()
        {
            string self = Application.ExecutablePath;
            using (RegistryKey root = Registry.CurrentUser.OpenSubKey(@"Control Panel\NotifyIconSettings"))
            {
                if (root == null) return null;
                foreach (string name in root.GetSubKeyNames())
                {
                    using (RegistryKey entry = root.OpenSubKey(name))
                    {
                        if (entry == null) continue;
                        string path = entry.GetValue("ExecutablePath") as string;
                        if (path == null) continue;
                        if (path.Equals(self, StringComparison.OrdinalIgnoreCase) ||
                            path.EndsWith("\\" + Path.GetFileName(self), StringComparison.OrdinalIgnoreCase) &&
                            path.IndexOf("TaskbarOutline", StringComparison.OrdinalIgnoreCase) >= 0)
                        {
                            return name;
                        }
                    }
                }
            }
            return null;
        }

        private void Poll()
        {
            _pollCount++;
            if (_pendingTrayWarning)
            {
                _pendingTrayWarning = false;
                ShowSettings();
                MessageBox.Show(
                    "系统托盘目前无法注册新图标（连 Windows 自带的托盘程序也注册失败，Shell_NotifyIcon 返回\"拒绝访问\"）。\n\n" +
                    "这是资源管理器/托盘服务的临时状态：注销或重启一次即可恢复，图标随后会出现在任务栏右下角。\n\n" +
                    "程序本身仍在运行，注入与描边功能不受影响。",
                    "Taskbar Outline", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            try
            {
                PollCore();
            }
            catch (Exception error)
            {
                Program.Trace("poll error: " + error.GetType().Name + " " + error.Message);
            }
            if (_pollCount % 8 == 1)
            {
                Program.Trace("poll#" + _pollCount + " paused=" + _paused + " lastPid=" + _lastPid);
            }
        }

        private void PollCore()
        {
            if (_paused) return;
            int pid = Injector.FindExplorerPid();
            if (pid == 0) return;

            if (pid != _lastPid)
            {
                if (_lastPid != 0 && (DateTime.UtcNow - _lastInject).TotalSeconds < 20)
                {
                    _recentRestarts++;
                    if (_recentRestarts >= 3)
                    {
                        _paused = true;
                        _pauseItem.Text = "恢复注入";
                        Log("explorer keeps restarting; injection paused for safety");
                        _tray.ShowBalloonTip(5000, "Taskbar Outline",
                            "任务栏反复重启，已暂停注入。右键菜单可以恢复。", ToolTipIcon.Warning);
                        return;
                    }
                }
                _lastPid = pid;
                _pidFirstSeen = DateTime.UtcNow;
                if (_lastInjectedPid != 0 && _lastInjectedPid != pid) _lastInjectedPid = 0;
            }

            if (_lastInjectedPid == pid) return;
            if ((DateTime.UtcNow - _lastAttempt).TotalSeconds < 3) return;

            // Give the shell a moment to load its taskbar XAML module; the DLL
            // also retries on its own when the module is not there yet.
            if ((DateTime.UtcNow - _pidFirstSeen).TotalSeconds < 2) return;

            _lastAttempt = DateTime.UtcNow;
            string result = _injector.Inject(pid);
            _lastInject = DateTime.UtcNow;
            if (result == "ok")
            {
                _lastInjectedPid = pid;
                Log("inject pid=" + pid + " -> ok");
            }
            else
            {
                Log("inject pid=" + pid + " -> " + result);
            }
            Program.Trace("poll: inject pid=" + pid + " -> " + result);
        }

        private void ForceInject()
        {
            int pid = Injector.FindExplorerPid();
            if (pid == 0)
            {
                _tray.ShowBalloonTip(2000, "Taskbar Outline", "没有找到任务栏进程。",
                    ToolTipIcon.Warning);
                return;
            }
            string result = _injector.Inject(pid);
            if (result == "ok") _lastInjectedPid = pid;
            Log("manual inject pid=" + pid + " -> " + result);
            _tray.ShowBalloonTip(2000, "Taskbar Outline", "注入结果：" + result, ToolTipIcon.Info);
        }

        private void TogglePause()
        {
            _paused = !_paused;
            _pauseItem.Text = _paused ? "恢复注入" : "暂停注入";
            Log("paused=" + _paused);
        }

        private void RestartTaskbar()
        {
            Log("restarting explorer");
            Injector.RestartExplorer();
            _lastPid = 0;
            _recentRestarts = 0;
        }

        private void ShowSettings()
        {
            Settings current = Settings.Load();
            using (var form = new SettingsForm(current))
            {
                if (form.ShowDialog() != DialogResult.OK || form.Result == null) return;
                form.Result.Save();
                Injector.SignalSettingsChanged();
                ApplyAutoStart(form.Result.AutoStart);
                Log("settings saved (leftPlate=" + form.Result.LeftIconPlate +
                    " rightPlate=" + form.Result.RightIconPlate + ")");
            }
        }

        private static void ApplyAutoStart(bool enabled)
        {
            const string runKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
            using (RegistryKey key = Registry.CurrentUser.OpenSubKey(runKey, true))
            {
                if (key == null) return;
                if (enabled)
                {
                    key.SetValue("TaskbarOutline", "\"" + Application.ExecutablePath + "\"");
                }
                else
                {
                    key.DeleteValue("TaskbarOutline", false);
                }
            }
        }

        private void OpenLog()
        {
            try { Process.Start("notepad.exe", _logPath); }
            catch { }
        }

        private void Uninstall()
        {
            string directory = Path.GetDirectoryName(Application.ExecutablePath);
            string uninstaller = directory == null ? null : Path.Combine(directory, "Uninstall.exe");
            if (uninstaller == null || !File.Exists(uninstaller))
            {
                MessageBox.Show("找不到 Uninstall.exe，请重新下载完整安装包。", "Taskbar Outline",
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            DialogResult confirm = MessageBox.Show(
                "将卸载 TaskbarOutline 并重启资源管理器（任务栏会闪一下）。\n\n继续吗？",
                "卸载 TaskbarOutline", MessageBoxButtons.OKCancel, MessageBoxIcon.Question);
            if (confirm != DialogResult.OK) return;
            try
            {
                Process.Start(new ProcessStartInfo(uninstaller) { UseShellExecute = true });
                ExitApp();
            }
            catch (Exception error)
            {
                MessageBox.Show("启动卸载程序失败：" + error.Message, "Taskbar Outline",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        private void ExitApp()
        {
            _watch.Stop();
            _tray.Visible = false;
            _tray.Dispose();
            Log("host exiting");
            ExitThread();
        }

        private void Log(string message)
        {
            try
            {
                File.AppendAllText(_logPath,
                    DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff") + " " + message +
                    Environment.NewLine);
            }
            catch (Exception error)
            {
                Program.Trace("logfail: " + error.GetType().Name + " " + error.Message +
                    " :: " + message);
            }
        }
    }

    internal static class Program
    {
        private static string _logDirectory;

        // Picks the first directory we can actually write to: next to the
        // executable, then %LOCALAPPDATA%\TaskbarOutline, then %TEMP%.
        internal static string LogDirectory()
        {
            if (_logDirectory != null) return _logDirectory;
            var candidates = new System.Collections.Generic.List<string>();
            string exeDirectory = Path.GetDirectoryName(Application.ExecutablePath);
            if (!string.IsNullOrEmpty(exeDirectory)) candidates.Add(exeDirectory);
            candidates.Add(Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "TaskbarOutline"));
            candidates.Add(Path.GetTempPath());

            foreach (string candidate in candidates)
            {
                try
                {
                    Directory.CreateDirectory(candidate);
                    string probe = Path.Combine(candidate, "write-probe.tmp");
                    File.WriteAllText(probe, "x");
                    File.Delete(probe);
                    _logDirectory = candidate;
                    return _logDirectory;
                }
                catch
                {
                }
            }
            _logDirectory = Path.GetTempPath();
            return _logDirectory;
        }

        [STAThread]
        private static void Main()
        {
            Trace("main-start");
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            string directory = Path.GetDirectoryName(Application.ExecutablePath);
            if (string.IsNullOrEmpty(directory)) directory = ".";
            string dllPath = Path.Combine(directory, "TaskbarOutline.Mod.dll");
            Trace("dllpath=" + dllPath + " exists=" + File.Exists(dllPath));
            if (!File.Exists(dllPath))
            {
                MessageBox.Show("缺少 TaskbarOutline.Mod.dll，请保持它与本程序在同一目录。",
                    "Taskbar Outline", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }

            bool created;
            using (var mutex = new Mutex(true, "Local\\TaskbarOutline.Host", out created))
            {
                Trace("mutex created=" + created);
                if (!created) return;
                var context = new TrayApp(dllPath);
                Trace("trayapp constructed");
                Application.Run(context);
                GC.KeepAlive(mutex);
            }
        }

        // Startup diagnostics: never throws, writes next to the executable.
        internal static void Trace(string message)
        {
            try
            {
                File.AppendAllText(Path.Combine(LogDirectory(), "host-trace.txt"),
                    DateTime.Now.ToString("HH:mm:ss.fff") + " " + message + Environment.NewLine);
            }
            catch
            {
            }
        }
    }
}

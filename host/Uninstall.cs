// TaskbarOutline 一键卸载程序
// 1. 结束托盘程序
// 2. 删除开机自启项
// 3. 重启资源管理器（让注入的模块随之卸载）
// 4. 删除安装目录与注册表设置
// 自身运行在 %TEMP% 副本中，所以能把安装目录整个删掉。

using System;
using System.Diagnostics;
using System.IO;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

namespace TaskbarOutlineUninstall
{
    internal static class Program
    {
        private const string ProductName = "TaskbarOutline";
        private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string SettingsRoot = @"Software\TaskbarOutline";

        [STAThread]
        private static void Main(string[] args)
        {
            Application.EnableVisualStyles();

            bool quiet = Array.Exists(args, a => string.Equals(a, "--quiet", StringComparison.OrdinalIgnoreCase));
            bool relaunched = Array.Exists(args, a => string.Equals(a, "--run", StringComparison.OrdinalIgnoreCase));

            if (!relaunched)
            {
                if (!quiet)
                {
                    DialogResult confirm = MessageBox.Show(
                        "将卸载 TaskbarOutline：\n\n" +
                        "· 结束托盘程序并删除开机自启\n" +
                        "· 重启一次资源管理器（任务栏会闪一下）\n" +
                        "· 删除程序文件与设置\n\n" +
                        "继续吗？",
                        "卸载 TaskbarOutline",
                        MessageBoxButtons.OKCancel, MessageBoxIcon.Question);
                    if (confirm != DialogResult.OK) return;
                }

                // 复制到临时目录再执行，才能删掉安装目录本身。
                string temp = Path.Combine(Path.GetTempPath(),
                    "TaskbarOutlineUninstall_" + Guid.NewGuid().ToString("N") + ".exe");
                try
                {
                    File.Copy(Application.ExecutablePath, temp, true);
                }
                catch (Exception error)
                {
                    MessageBox.Show("无法准备卸载程序：" + error.Message, "卸载失败",
                        MessageBoxButtons.OK, MessageBoxIcon.Error);
                    return;
                }

                var startInfo = new ProcessStartInfo(temp, "--run" + (quiet ? " --quiet" : string.Empty));
                startInfo.UseShellExecute = true;
                Process.Start(startInfo);
                return;
            }

            try
            {
                RunUninstall(quiet);
            }
            catch (Exception error)
            {
                MessageBox.Show("卸载过程中出错：" + error.Message + "\n\n" +
                    "可以手工删除目录并移除自启项。", "卸载失败",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
            }

            ScheduleSelfDelete();
        }

        private static void RunUninstall(bool quiet)
        {
            Thread.Sleep(600);

            // 1. 结束托盘程序
            foreach (Process process in Process.GetProcessesByName(ProductName))
            {
                try { process.Kill(); process.WaitForExit(3000); }
                catch { }
            }

            // 2. 删除自启项
            using (RegistryKey run = Registry.CurrentUser.OpenSubKey(RunKey, true))
            {
                if (run != null) run.DeleteValue(ProductName, false);
            }

            // 3. 重启资源管理器，让注入的模块卸载（模块被占用时无法删除）
            bool restarted = RestartExplorer();

            // 4. 删除安装目录
            string installDir = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), ProductName);
            string leftover = string.Empty;
            if (Directory.Exists(installDir))
            {
                for (int attempt = 0; attempt < 10; attempt++)
                {
                    try
                    {
                        Directory.Delete(installDir, true);
                        leftover = string.Empty;
                        break;
                    }
                    catch (Exception error)
                    {
                        leftover = error.Message;
                        Thread.Sleep(800);
                    }
                }
            }

            // 5. 删除设置
            try
            {
                Registry.CurrentUser.DeleteSubKeyTree(SettingsRoot, false);
            }
            catch
            {
            }

            if (!quiet)
            {
                string message = "TaskbarOutline 已卸载。";
                if (restarted) message += "\n\n资源管理器已重启，任务栏已恢复原生外观。";
                else message += "\n\n未能自动重启资源管理器，请注销或手动重启一次。";
                if (!string.IsNullOrEmpty(leftover))
                {
                    message += "\n\n仍有文件未能删除（" + leftover + "）。" +
                        "\n重启电脑后再删除该目录即可：\n" + installDir;
                }
                MessageBox.Show(message, "卸载完成", MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
        }

        private static bool RestartExplorer()
        {
            try
            {
                IntPtr taskbar = FindWindow("Shell_TrayWnd", null);
                int pid = 0;
                if (taskbar != IntPtr.Zero)
                {
                    uint windowPid;
                    GetWindowThreadProcessId(taskbar, out windowPid);
                    pid = (int)windowPid;
                }

                if (pid != 0)
                {
                    using (Process process = Process.GetProcessById(pid)) process.Kill();
                    Thread.Sleep(2500);
                }
                else
                {
                    foreach (Process process in Process.GetProcessesByName("explorer"))
                    {
                        try { process.Kill(); process.Dispose(); }
                        catch { }
                    }
                    Thread.Sleep(2500);
                }

                Process.Start("explorer.exe");
                Thread.Sleep(1500);

                // 等任务栏窗口回来
                for (int attempt = 0; attempt < 20; attempt++)
                {
                    if (FindWindow("Shell_TrayWnd", null) != IntPtr.Zero) return true;
                    Thread.Sleep(500);
                }
                return false;
            }
            catch
            {
                return false;
            }
        }

        private static void ScheduleSelfDelete()
        {
            try
            {
                string self = Application.ExecutablePath;
                string command = "/c ping 127.0.0.1 -n 3 > nul & del /f /q \"" + self + "\"";
                var startInfo = new ProcessStartInfo("cmd.exe", command);
                startInfo.CreateNoWindow = true;
                startInfo.UseShellExecute = false;
                Process.Start(startInfo);
            }
            catch
            {
            }
        }

        [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
        private static extern IntPtr FindWindow(string className, string windowName);

        [System.Runtime.InteropServices.DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);
    }
}
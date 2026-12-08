// Instalador do Aurea PC (desktop/installer/build.ps1 monta o arquivo final).
// Instala só para quem está usando o Windows, sem pedir administrador. O mesmo
// programa, sem o pacote no fim, vira o desinstalador dentro da pasta do Aurea.
//   Aurea-Setup.exe                      janela
//   Aurea-Setup.exe /S [/D=pasta] [/nolinks]   sem janela (0 = certo, 1 = erro em %TEMP%\aurea-setup.log)
//   Desinstalar.exe /uninstall [/S]
// C# 5 (o compilador que já vem no Windows).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;

[assembly: AssemblyTitle("Aurea")]
[assembly: AssemblyProduct("Aurea")]
[assembly: AssemblyCompany("Aurea")]
[assembly: AssemblyDescription("Instalador do Aurea")]

/// <summary>Compressão LZMS do próprio Windows (8 ou mais novo).</summary>
static class Lzms
{
    const uint Algorithm = 5;
    [DllImport("cabinet.dll", SetLastError = true)] static extern bool CreateCompressor(uint a, IntPtr r, out IntPtr h);
    [DllImport("cabinet.dll", SetLastError = true)] static extern bool SetCompressorInformation(IntPtr h, int kind, ref uint value, IntPtr size);
    [DllImport("cabinet.dll", SetLastError = true)] static extern bool Compress(IntPtr h, byte[] src, IntPtr n, byte[] dst, IntPtr cap, out IntPtr done);
    [DllImport("cabinet.dll")] static extern bool CloseCompressor(IntPtr h);
    [DllImport("cabinet.dll", SetLastError = true)] static extern bool CreateDecompressor(uint a, IntPtr r, out IntPtr h);
    [DllImport("cabinet.dll", SetLastError = true)] static extern bool Decompress(IntPtr h, byte[] src, IntPtr n, byte[] dst, IntPtr cap, out IntPtr done);
    [DllImport("cabinet.dll")] static extern bool CloseDecompressor(IntPtr h);

    public static byte[] Pack(byte[] src, int n)
    {
        IntPtr h, done;
        if (!CreateCompressor(Algorithm, IntPtr.Zero, out h)) throw new System.ComponentModel.Win32Exception();
        try
        {
            uint block = (uint)Math.Max(n, 1 << 20);
            SetCompressorInformation(h, 1, ref block, (IntPtr)4);
            var dst = new byte[n + n / 8 + 65536];
            if (!Compress(h, src, (IntPtr)n, dst, (IntPtr)dst.Length, out done)) throw new System.ComponentModel.Win32Exception();
            Array.Resize(ref dst, (int)done);
            return dst;
        }
        finally { CloseCompressor(h); }
    }

    public static void Unpack(byte[] src, byte[] dst, int size)
    {
        IntPtr h, done;
        if (!CreateDecompressor(Algorithm, IntPtr.Zero, out h)) throw new System.ComponentModel.Win32Exception();
        try
        {
            if (!Decompress(h, src, (IntPtr)src.Length, dst, (IntPtr)size, out done) || (int)done != size)
                throw new InvalidDataException("pacote");
        }
        finally { CloseDecompressor(h); }
    }
}

class Entry { public string Path; public long Size; public long Ticks; }

/// <summary>O pacote no fim do .exe: blocos comprimidos, o índice e o rodapé.</summary>
class Package
{
    const string Magic = "AUREASETUP1";
    public const int Chunk = 48 << 20;
    public string Version = "";
    public List<Entry> Files = new List<Entry>();
    readonly List<long[]> chunks = new List<long[]>();      // início, comprimido, aberto
    readonly List<string> hashes = new List<string>();
    readonly string exe;
    public long Total { get { return Files.Sum(f => f.Size); } }

    Package(string exe) { this.exe = exe; }

    static string Hash(byte[] b) { using (var s = SHA256.Create()) return BitConverter.ToString(s.ComputeHash(b)); }

    public static Package Open(string exe)
    {
        using (var f = File.OpenRead(exe))
        {
            if (f.Length < 64) return null;
            f.Seek(-19, SeekOrigin.End);
            var r = new BinaryReader(f);
            long at = r.ReadInt64();
            if (Encoding.ASCII.GetString(r.ReadBytes(11)) != Magic || at <= 0 || at >= f.Length) return null;
            f.Position = at;
            var p = new Package(exe) { Version = r.ReadString() };
            for (int i = r.ReadInt32(); i > 0; i--) { p.chunks.Add(new[] { r.ReadInt64(), r.ReadInt64(), r.ReadInt64() }); p.hashes.Add(r.ReadString()); }
            for (int i = r.ReadInt32(); i > 0; i--) p.Files.Add(new Entry { Path = r.ReadString(), Size = r.ReadInt64(), Ticks = r.ReadInt64() });
            return p;
        }
    }

    /// <summary>Monta: stub + pasta do programa → instalador.</summary>
    public static void Build(string stub, string dir, string version, string output)
    {
        dir = Path.GetFullPath(dir).TrimEnd('\\') + "\\";
        var p = new Package(output) { Version = version };
        // Extensões juntas comprimem melhor.
        var names = Directory.GetFiles(dir, "*", SearchOption.AllDirectories).OrderBy(x => Path.GetExtension(x)).ThenBy(x => x).ToList();
        File.Copy(stub, output, true);
        using (var o = new FileStream(output, FileMode.Append))
        {
            var buf = new byte[Chunk]; int used = 0;
            Action flush = () =>
            {
                if (used == 0) return;
                var packed = Lzms.Pack(buf, used);
                p.chunks.Add(new[] { o.Position, (long)packed.Length, (long)used }); p.hashes.Add(Hash(packed));
                o.Write(packed, 0, packed.Length); used = 0;
                Console.WriteLine("bloco " + p.chunks.Count + ": " + (packed.Length >> 20) + " MB");
            };
            foreach (var n in names)
            {
                var info = new FileInfo(n);
                p.Files.Add(new Entry { Path = n.Substring(dir.Length), Size = info.Length, Ticks = info.LastWriteTimeUtc.Ticks });
                using (var f = File.OpenRead(n))
                    for (;;)
                    {
                        int got = f.Read(buf, used, Chunk - used);
                        if (got == 0) break;
                        used += got;
                        if (used == Chunk) flush();
                    }
            }
            flush();
            long at = o.Position;
            var w = new BinaryWriter(o);
            w.Write(version);
            w.Write(p.chunks.Count);
            for (int i = 0; i < p.chunks.Count; i++) { foreach (var v in p.chunks[i]) w.Write(v); w.Write(p.hashes[i]); }
            w.Write(p.Files.Count);
            foreach (var f in p.Files) { w.Write(f.Path); w.Write(f.Size); w.Write(f.Ticks); }
            w.Write(at); w.Write(Encoding.ASCII.GetBytes(Magic));
            w.Flush();
        }
    }

    public void Extract(string dir, Action<double> progress)
    {
        long total = Math.Max(1, Total), done = 0;
        int file = 0; long left = -1; FileStream o = null;
        var open = new byte[Chunk];
        var root = Path.GetFullPath(dir).TrimEnd('\\') + "\\";
        try
        {
            using (var f = File.OpenRead(exe))
                for (int c = 0; c <= chunks.Count; c++)
                {
                    int size = 0, at = 0;
                    if (c < chunks.Count)
                    {
                        f.Position = chunks[c][0];
                        var packed = new BinaryReader(f).ReadBytes((int)chunks[c][1]);
                        if (Hash(packed) != hashes[c]) throw new InvalidDataException("pacote");
                        size = (int)chunks[c][2];
                        Lzms.Unpack(packed, open, size);
                    }
                    while (file < Files.Count)
                    {
                        var e = Files[file];
                        if (o == null)
                        {
                            var path = Path.GetFullPath(Path.Combine(root, e.Path));
                            if (!path.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("pacote");
                            Directory.CreateDirectory(Path.GetDirectoryName(path));
                            o = File.Create(path); left = e.Size;
                        }
                        int n = (int)Math.Min(left, size - at);
                        if (n > 0) { o.Write(open, at, n); at += n; left -= n; done += n; progress((double)done / total); }
                        if (left > 0) break;
                        var name = o.Name; o.Dispose(); o = null;
                        File.SetLastWriteTimeUtc(name, new DateTime(e.Ticks, DateTimeKind.Utc));
                        file++;
                    }
                }
            if (file != Files.Count) throw new InvalidDataException("pacote");
        }
        finally { if (o != null) o.Dispose(); }
    }
}

static class Setup
{
    public const string App = "Aurea PC.exe", Remove = "Desinstalar.exe", List = "instalado.txt";
    const string Key = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\AureaPC";
    const string Protocol = @"Software\Classes\aurea";
    public static string Self { get { return Assembly.GetExecutingAssembly().Location; } }

    public static string Installed()
    {
        using (var k = Registry.CurrentUser.OpenSubKey(Key))
        {
            var d = k == null ? null : k.GetValue("InstallLocation") as string;
            return d != null && File.Exists(Path.Combine(d, List)) ? d : null;
        }
    }

    public static string DefaultDir()
    {
        return Installed() ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), @"Programs\Aurea");
    }

    /// <summary>Uma pasta com outras coisas dentro nunca vira a do Aurea: ganha uma subpasta.</summary>
    public static string Fit(string dir)
    {
        dir = Path.GetFullPath(dir);
        bool ours = File.Exists(Path.Combine(dir, List));
        bool empty = !Directory.Exists(dir) || !Directory.EnumerateFileSystemEntries(dir).Any();
        return (ours || empty) && Path.GetPathRoot(dir) != dir ? dir : Path.Combine(dir, "Aurea");
    }

    public static bool Running(string dir)
    {
        var exe = Path.Combine(dir, App);
        foreach (var p in Process.GetProcessesByName(Path.GetFileNameWithoutExtension(App)))
            try { if (string.Equals(p.MainModule.FileName, exe, StringComparison.OrdinalIgnoreCase)) return true; } catch { }
        return false;
    }

    /// <summary>Apaga só o que o instalador pôs (e o arquivo de início rápido que o Aurea refaz).</summary>
    static void Delete(string dir)
    {
        var list = Path.Combine(dir, List);
        if (!File.Exists(list)) return;
        var root = Path.GetFullPath(dir).TrimEnd('\\') + "\\";
        var names = File.ReadAllLines(list, Encoding.UTF8).Concat(new[] { @"app\aurea.jsa", Remove }).ToList();
        foreach (var n in names.Where(x => x.Length > 0))
        {
            var path = Path.GetFullPath(Path.Combine(root, n));
            if (!path.StartsWith(root, StringComparison.OrdinalIgnoreCase)) continue;
            try { if (File.Exists(path)) { File.SetAttributes(path, FileAttributes.Normal); File.Delete(path); } } catch { }
        }
        try { File.Delete(list); } catch { }
        if (Directory.Exists(dir))
            foreach (var d in Directory.GetDirectories(dir, "*", SearchOption.AllDirectories).OrderByDescending(x => x.Length).Concat(new[] { dir }))
                try { if (!Directory.EnumerateFileSystemEntries(d).Any()) Directory.Delete(d); } catch { }
    }

    static string Programs { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "Aurea.lnk"); } }
    static string Desktop { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "Aurea.lnk"); } }

    static void Link(string lnk, string dir)
    {
        dynamic shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
        dynamic s = shell.CreateShortcut(lnk);
        s.TargetPath = Path.Combine(dir, App); s.WorkingDirectory = dir; s.Description = "Aurea";
        s.Save();
    }

    public static void Install(Package p, string dir, bool desktop, bool links, Action<double> progress)
    {
        dir = Fit(dir);
        if (Running(dir)) throw new InvalidOperationException(T.Close);
        var drive = new DriveInfo(Path.GetPathRoot(dir));
        if (drive.AvailableFreeSpace < p.Total + (300L << 20)) throw new InvalidOperationException(string.Format(T.Space, (p.Total >> 20) + 300));
        // A versão nova é aberta ao lado e só então troca de lugar: uma queda no meio não estraga a atual.
        string fresh = dir + ".novo", old = dir + ".antigo";
        if (Directory.Exists(fresh)) Directory.Delete(fresh, true);
        Delete(old);
        try
        {
            Directory.CreateDirectory(fresh);
            p.Extract(fresh, progress);
            File.WriteAllLines(Path.Combine(fresh, List), p.Files.Select(f => f.Path).ToArray(), new UTF8Encoding(false));
            Stub(Path.Combine(fresh, Remove));
            if (Directory.Exists(dir))
            {
                if (File.Exists(Path.Combine(dir, List))) Directory.Move(dir, old); else Directory.Delete(dir);
            }
            try { Directory.Move(fresh, dir); }
            catch { if (Directory.Exists(old) && !Directory.Exists(dir)) Directory.Move(old, dir); throw; }
        }
        catch { try { if (Directory.Exists(fresh)) Directory.Delete(fresh, true); } catch { } throw; }
        Delete(old);
        using (var k = Registry.CurrentUser.CreateSubKey(Key))
        {
            var un = "\"" + Path.Combine(dir, Remove) + "\" /uninstall";
            k.SetValue("DisplayName", "Aurea"); k.SetValue("DisplayVersion", p.Version); k.SetValue("Publisher", "Aurea");
            k.SetValue("DisplayIcon", Path.Combine(dir, App)); k.SetValue("InstallLocation", dir);
            k.SetValue("UninstallString", un); k.SetValue("QuietUninstallString", un + " /S");
            k.SetValue("EstimatedSize", (int)(p.Total >> 10), RegistryValueKind.DWord);
            k.SetValue("NoModify", 1, RegistryValueKind.DWord); k.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        }
        // aurea://mcp/pair?code=…: o site do agente abre o AureaMCP com o código preenchido.
        using (var k = Registry.CurrentUser.CreateSubKey(Protocol))
        {
            k.SetValue("", "Aurea"); k.SetValue("URL Protocol", "");
            using (var c = k.CreateSubKey(@"shell\open\command")) c.SetValue("", "\"" + Path.Combine(dir, App) + "\" \"%1\"");
        }
        if (!links) return;
        Link(Programs, dir);
        if (desktop) Link(Desktop, dir);
    }

    /// <summary>O próprio programa, sem o pacote do fim.</summary>
    static void Stub(string path)
    {
        using (var r = Assembly.GetExecutingAssembly().GetManifestResourceStream("stub"))
        using (var o = File.Create(path)) r.CopyTo(o);
    }

    public static void Uninstall(string dir)
    {
        if (Running(dir)) throw new InvalidOperationException(T.Close);
        Delete(dir);
        bool mine = false;
        using (var k = Registry.CurrentUser.OpenSubKey(Key))
            mine = k != null && string.Equals(k.GetValue("InstallLocation") as string, dir, StringComparison.OrdinalIgnoreCase);
        if (!mine) return;
        Registry.CurrentUser.DeleteSubKeyTree(Key, false);
        Registry.CurrentUser.DeleteSubKeyTree(Protocol, false);
        foreach (var l in new[] { Programs, Desktop })
            try
            {
                if (!File.Exists(l)) continue;
                dynamic shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
                string target = shell.CreateShortcut(l).TargetPath;
                if (string.Equals(target, Path.Combine(dir, App), StringComparison.OrdinalIgnoreCase)) File.Delete(l);
            }
            catch { }
    }
}

/// <summary>Textos em português, espanhol e inglês, pelo idioma do Windows.</summary>
static class T
{
    static readonly int L = Lang();
    static int Lang() { var c = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName; return c == "pt" ? 0 : c == "es" ? 1 : 2; }
    static string P(string pt, string es, string en) { return L == 0 ? pt : L == 1 ? es : en; }
    public static string Tag = P("Editor de vídeo e motion", "Editor de video y motion", "Video and motion editor");
    public static string Go = P("Instalar", "Instalar", "Install");
    public static string Update = P("Atualizar", "Actualizar", "Update");
    public static string Folder = P("Pasta", "Carpeta", "Folder");
    public static string Change = P("Alterar", "Cambiar", "Change");
    public static string Desk = P("Criar atalho na área de trabalho", "Crear acceso directo en el escritorio", "Create a desktop shortcut");
    public static string Busy = P("Instalando…", "Instalando…", "Installing…");
    public static string Done = P("Aurea instalado", "Aurea instalado", "Aurea is installed");
    public static string Open = P("Abrir o Aurea", "Abrir Aurea", "Open Aurea");
    public static string Retry = P("Tentar de novo", "Reintentar", "Try again");
    public static string Close = P("Feche o Aurea e tente de novo.", "Cierra Aurea e inténtalo de nuevo.", "Close Aurea and try again.");
    public static string Space = P("Falta espaço no disco: são necessários {0} MB.", "Falta espacio en el disco: se necesitan {0} MB.", "Not enough disk space: {0} MB needed.");
    public static string Broken = P("O instalador está incompleto. Baixe o arquivo de novo.", "El instalador está incompleto. Descarga el archivo de nuevo.", "This installer is incomplete. Download it again.");
    public static string Ask = P("Remover o Aurea deste computador?", "¿Quitar Aurea de este computador?", "Remove Aurea from this computer?");
    public static string Keep = P("Seus projetos e configurações continuam guardados.", "Tus proyectos y ajustes se conservan.", "Your projects and settings are kept.");
    public static string Del = P("Remover", "Quitar", "Remove");
    public static string Gone = P("Aurea removido", "Aurea eliminado", "Aurea was removed");
    public static string End = P("Fechar", "Cerrar", "Close");
    public static string Mini = P("Minimizar", "Minimizar", "Minimize");
}

class SetupWindow : Window
{
    static Brush B(string hex) { var b = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex)); b.Freeze(); return b; }
    static readonly Brush Back = B("#0D0E12"), Card = B("#1A1C23"), Line = B("#2A2D37"), Ink = B("#F4F5F8"), Soft = B("#9DA3B2"), Blue = B("#1F62F2"), BlueHot = B("#3B78FF"), Track = B("#23262F");
    readonly Package pack; readonly string removing;
    readonly TextBlock title, note; readonly StackPanel options; readonly Border button, bar, fill; readonly TextBlock label;
    readonly TextBox path; readonly CheckBox desk; Action action; bool busy;

    public SetupWindow(Package p, string remove)
    {
        pack = p; removing = remove;
        Title = "Aurea"; Width = 560; Height = 420; ResizeMode = ResizeMode.CanMinimize; WindowStyle = WindowStyle.None;
        WindowStartupLocation = WindowStartupLocation.CenterScreen; Background = Back; Foreground = Ink;
        FontFamily = new FontFamily("Segoe UI"); FontSize = 14; UseLayoutRounding = true;
        BorderBrush = Line; BorderThickness = new Thickness(1);
        var root = new Grid(); Content = root;
        root.Background = Brushes.Transparent; root.MouseLeftButtonDown += (s, e) => { if (e.ButtonState == MouseButtonState.Pressed) DragMove(); };

        var tops = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Top };
        tops.Children.Add(TopButton("", T.Mini, () => WindowState = WindowState.Minimized));
        tops.Children.Add(TopButton("", T.End, () => { if (!busy) Close(); }));
        Closing += (s, e) => e.Cancel = busy;

        var col = new StackPanel { Margin = new Thickness(56, 34, 56, 0) };
        var logo = new BitmapImage(); logo.BeginInit(); logo.StreamSource = Assembly.GetExecutingAssembly().GetManifestResourceStream("logo"); logo.CacheOption = BitmapCacheOption.OnLoad; logo.EndInit();
        // O desenho ocupa o meio da imagem (640 px): corta a sobra.
        col.Children.Add(new Image { Source = new CroppedBitmap(logo, new Int32Rect(200, 210, 240, 210)), Height = 84 });
        title = new TextBlock { Text = remove == null ? "Aurea" : T.Ask, FontSize = remove == null ? 28 : 21, FontWeight = FontWeights.SemiBold, TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 12, 0, 0) };
        note = new TextBlock { Text = remove == null ? T.Tag + (p == null ? "" : "  ·  " + p.Version) : T.Keep, Foreground = Soft, TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 18) };
        col.Children.Add(title); col.Children.Add(note);

        options = new StackPanel { Visibility = remove == null ? Visibility.Visible : Visibility.Collapsed };
        var row = new DockPanel { LastChildFill = true };
        var change = new TextBlock { Text = T.Change, Foreground = BlueHot, Cursor = Cursors.Hand, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(12, 0, 2, 0), FontWeight = FontWeights.SemiBold };
        change.MouseLeftButtonUp += (s, e) => Pick(); DockPanel.SetDock(change, Dock.Right); row.Children.Add(change);
        path = new TextBox { Text = Setup.DefaultDir(), Background = Brushes.Transparent, Foreground = Ink, CaretBrush = Ink, BorderThickness = new Thickness(0), VerticalContentAlignment = VerticalAlignment.Center, FontSize = 13 };
        System.Windows.Automation.AutomationProperties.SetName(path, T.Folder);
        row.Children.Add(path);
        options.Children.Add(new Border { Background = Card, CornerRadius = new CornerRadius(10), Padding = new Thickness(12, 0, 12, 0), Height = 40, Child = row });
        desk = new CheckBox { Content = T.Desk, IsChecked = true, Foreground = Ink, Margin = new Thickness(2, 12, 0, 0), VerticalContentAlignment = VerticalAlignment.Center };
        options.Children.Add(desk);
        col.Children.Add(options);

        fill = new Border { Background = Blue, CornerRadius = new CornerRadius(4), HorizontalAlignment = HorizontalAlignment.Left, Width = 0 };
        bar = new Border { Background = Track, CornerRadius = new CornerRadius(4), Height = 8, Child = fill, Margin = new Thickness(0, 24, 0, 0), Visibility = Visibility.Collapsed };
        col.Children.Add(bar);

        label = new TextBlock { FontSize = 15, FontWeight = FontWeights.SemiBold, Foreground = Brushes.White, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        button = new Border { Background = Blue, CornerRadius = new CornerRadius(12), Height = 46, Cursor = Cursors.Hand, Child = label, Focusable = true, VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(56, 0, 56, 34) };
        button.MouseEnter += (s, e) => button.Background = BlueHot; button.MouseLeave += (s, e) => button.Background = Blue;
        button.MouseLeftButtonDown += (s, e) => e.Handled = true;
        button.MouseLeftButtonUp += (s, e) => { if (action != null) action(); };
        KeyDown += (s, e) => { if (e.Key == Key.Enter && action != null) action(); else if (e.Key == Key.Escape && !busy) Close(); };
        root.Children.Add(col); root.Children.Add(button); root.Children.Add(tops);

        if (remove != null) Button(T.Del, Uninstall);
        else if (p == null) { options.Visibility = Visibility.Collapsed; note.Text = T.Broken; Button(T.End, Close); }
        else Button(Setup.Installed() != null ? T.Update : T.Go, Install);
    }

    Border TopButton(string glyph, string name, Action act)
    {
        var b = new Border { Width = 44, Height = 34, Background = Brushes.Transparent, Child = new TextBlock { Text = glyph, FontFamily = new FontFamily("Segoe MDL2 Assets"), FontSize = 10, Foreground = Soft, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center }, ToolTip = name };
        System.Windows.Automation.AutomationProperties.SetName(b, name);
        b.MouseEnter += (s, e) => b.Background = Card; b.MouseLeave += (s, e) => b.Background = Brushes.Transparent;
        b.MouseLeftButtonDown += (s, e) => e.Handled = true; b.MouseLeftButtonUp += (s, e) => act();
        return b;
    }

    void Button(string text, Action act)
    {
        label.Text = text; action = act; button.Visibility = act == null ? Visibility.Collapsed : Visibility.Visible;
        System.Windows.Automation.AutomationProperties.SetName(button, text);
    }

    void Pick()
    {
        using (var d = new System.Windows.Forms.FolderBrowserDialog { SelectedPath = path.Text })
            if (d.ShowDialog() == System.Windows.Forms.DialogResult.OK) path.Text = Setup.Fit(d.SelectedPath);
    }

    void Work(Action job, Action ok)
    {
        busy = true; Button("", null);
        new Thread(() =>
        {
            Exception error = null;
            try { job(); } catch (Exception e) { error = e; }
            Dispatcher.BeginInvoke(new Action(() =>
            {
                busy = false;
                if (error == null) { ok(); return; }
                bar.Visibility = Visibility.Collapsed;
                note.Text = error is InvalidDataException ? T.Broken : error.Message;
                options.Visibility = removing == null ? Visibility.Visible : Visibility.Collapsed;
                title.Text = "Aurea";
                Button(T.Retry, removing == null ? new Action(Install) : Uninstall);
            }));
        }) { IsBackground = false }.Start();
    }

    void Install()
    {
        string dir = path.Text; bool shortcut = desk.IsChecked == true;
        options.Visibility = Visibility.Collapsed; bar.Visibility = Visibility.Visible; fill.Width = 0;
        note.Text = T.Busy;
        int last = -1;
        Work(() =>
        {
            dir = Setup.Fit(dir);
            Setup.Install(pack, dir, shortcut, true, v =>
            {
                int pct = (int)(v * 100); if (pct == last) return; last = pct;
                Dispatcher.BeginInvoke(new Action(() => { fill.Width = bar.ActualWidth * pct / 100.0; note.Text = T.Busy + "  " + pct + "%"; }));
            });
        }, () =>
        {
            bar.Visibility = Visibility.Collapsed; title.Text = T.Done; note.Text = "";
            Button(T.Open, () => { Process.Start(new ProcessStartInfo(Path.Combine(dir, Setup.App)) { WorkingDirectory = dir }); Close(); });
        });
    }

    void Uninstall()
    {
        note.Text = "";
        Work(() => Setup.Uninstall(removing), () => { title.Text = T.Gone; note.Text = T.Keep; Button(T.End, Close); });
    }
}

static class Program
{
    [STAThread]
    static int Main(string[] a)
    {
        bool quiet = a.Any(x => x.Equals("/S", StringComparison.OrdinalIgnoreCase));
        try
        {
            if (a.Length == 5 && a[0] == "/build") { Package.Build(a[1], a[2], a[3], a[4]); return 0; }
            if (a.Contains("/uninstall"))
            {
                // Um programa aberto não se apaga: roda de uma cópia na pasta temporária.
                var from = a.FirstOrDefault(x => x.StartsWith("/from="));
                if (from == null)
                {
                    var tmp = Path.Combine(Path.GetTempPath(), "aurea-desinstalar-" + Guid.NewGuid().ToString("N") + ".exe");
                    File.Copy(Setup.Self, tmp);
                    var run = Process.Start(new ProcessStartInfo(tmp, "/uninstall " + (quiet ? "/S " : "") + "\"/from=" + Path.GetDirectoryName(Setup.Self) + "\"") { UseShellExecute = false });
                    return 0;
                }
                var dir = from.Substring(6);
                int code = 0;
                if (quiet) { Thread.Sleep(800); Setup.Uninstall(dir); } else code = new Application().Run(new SetupWindow(null, dir));
                // A cópia temporária sai quando este programa fechar.
                Process.Start(new ProcessStartInfo("cmd.exe", "/c ping -n 3 127.0.0.1 >nul & del \"" + Setup.Self + "\"") { CreateNoWindow = true, UseShellExecute = false });
                return code;
            }
            Package p = null;
            try { p = Package.Open(Setup.Self); } catch (EndOfStreamException) { }
            if (quiet)
            {
                if (p == null) throw new InvalidDataException(T.Broken);
                var d = a.FirstOrDefault(x => x.StartsWith("/D="));
                Setup.Install(p, d == null ? Setup.DefaultDir() : d.Substring(3), true, !a.Contains("/nolinks"), v => { });
                return 0;
            }
            return new Application().Run(new SetupWindow(p, null));
        }
        catch (Exception e)
        {
            File.WriteAllText(Path.Combine(Path.GetTempPath(), "aurea-setup.log"), e.ToString());
            if (!quiet) MessageBox.Show(e.Message, "Aurea");
            return 1;
        }
    }
}

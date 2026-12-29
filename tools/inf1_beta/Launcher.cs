// inFamous 1 (port para PC): instalador + launcher num programa só. C# 5 (csc do próprio Windows). MIT.
//   sem argumentos: instala (se falta) ou abre o launcher / o jogo, conforme a opção
//   --launcher  abre o launcher sempre      --play  inicia o jogo direto
//   --auto --game X [--pup Y] [--dest Z]    instalação sem perguntas (testes)     --shot arq.png pagina idioma   desenha a janela num PNG (testes)
using System; using System.Collections.Generic; using System.Diagnostics; using System.Drawing; using System.Drawing.Drawing2D; using System.IO; using System.IO.Compression;
using System.Linq; using System.Reflection; using System.Runtime.InteropServices; using System.Text; using System.Threading; using System.Windows.Forms;
[assembly: AssemblyTitle("inFamous 1 - PC port (beta)")] [assembly: AssemblyProduct("inFamous 1 - PC port")] [assembly: AssemblyVersion("0.1.0.0")] [assembly: AssemblyFileVersion("0.1.0.0")]

static class T {
    public static int L = 1; public static readonly string[] Codes = { "pt", "en", "es", "fr" }, Names = { "Português (Brasil)", "English", "Español", "Français" };
    static readonly Dictionary<string, string[]> D = new Dictionary<string, string[]> {
        {"beta", new[]{"Port para PC, versão beta","PC port, beta version","Port para PC, versión beta","Portage PC, version bêta"}},
        {"uilang", new[]{"Idioma do launcher","Launcher language","Idioma del launcher","Langue du lanceur"}},
        {"i_title", new[]{"Instalação","Setup","Instalación","Installation"}},
        {"i_intro", new[]{"Escolha a sua cópia do jogo de PS3. Não precisa de emulador. Seus arquivos são só lidos.","Choose your own copy of the PS3 game. No emulator needed. Your files are only read.","Elige tu copia del juego de PS3. No hace falta emulador. Tus archivos solo se leen.","Choisissez votre copie du jeu PS3. Aucun émulateur requis. Vos fichiers sont seulement lus."}},
        {"i_game", new[]{"Jogo (pasta com PS3_GAME, EBOOT.BIN ou ISO)","Game (folder with PS3_GAME, EBOOT.BIN or ISO)","Juego (carpeta con PS3_GAME, EBOOT.BIN o ISO)","Jeu (dossier avec PS3_GAME, EBOOT.BIN ou ISO)"}},
        {"folder", new[]{"Pasta…","Folder…","Carpeta…","Dossier…"}}, {"file", new[]{"Arquivo…","File…","Archivo…","Fichier…"}},
        {"i_fw", new[]{"Firmware do PS3 (PS3UPDAT.PUP)","PS3 firmware (PS3UPDAT.PUP)","Firmware de PS3 (PS3UPDAT.PUP)","Firmware PS3 (PS3UPDAT.PUP)"}},
        {"i_fwhow", new[]{"Firmware do PS3: baixado sozinho do site da Sony (197 MB). Não precisa fazer nada.","PS3 firmware: downloaded from Sony by itself (197 MB). Nothing to do.","Firmware de PS3: se descarga solo desde Sony (197 MB). No hay que hacer nada.","Firmware PS3 : téléchargé tout seul chez Sony (197 Mo). Rien à faire."}},
        {"i_fwown", new[]{"Já tenho o PS3UPDAT.PUP","I already have PS3UPDAT.PUP","Ya tengo el PS3UPDAT.PUP","J'ai déjà PS3UPDAT.PUP"}},
        {"i_fwauto", new[]{"vazio = baixar do site da Sony (197 MB)","empty = download from Sony (197 MB)","vacío = descargar de Sony (197 MB)","vide = télécharger chez Sony (197 Mo)"}},
        {"i_dest", new[]{"Instalar em","Install to","Instalar en","Installer dans"}},
        {"i_copy", new[]{"Copiar os arquivos do jogo para a pasta da instalação (mais 7 GB)","Copy the game files into the install folder (7 GB more)","Copiar los archivos del juego a la carpeta de instalación (7 GB más)","Copier les fichiers du jeu dans le dossier d'installation (7 Go de plus)"}},
        {"i_short", new[]{"Criar atalho na área de trabalho","Create a desktop shortcut","Crear acceso directo en el escritorio","Créer un raccourci sur le bureau"}},
        {"i_mode", new[]{"O atalho abre","The shortcut opens","El acceso directo abre","Le raccourci ouvre"}},
        {"m_launcher", new[]{"o launcher","the launcher","el launcher","le lanceur"}}, {"m_game", new[]{"o jogo direto","the game directly","el juego directamente","le jeu directement"}},
        {"i_go", new[]{"Instalar","Install","Instalar","Installer"}}, {"cancel", new[]{"Cancelar","Cancel","Cancelar","Annuler"}}, {"back", new[]{"Voltar","Back","Volver","Retour"}},
        {"s_extract", new[]{"Copiando o programa…","Copying the program…","Copiando el programa…","Copie du programme…"}},
        {"s_check", new[]{"Conferindo o jogo…","Checking the game…","Comprobando el juego…","Vérification du jeu…"}},
        {"s_firmware", new[]{"Preparando o firmware do PS3…","Preparing the PS3 firmware…","Preparando el firmware de PS3…","Préparation du firmware PS3…"}},
        {"s_files", new[]{"Preparando os arquivos…","Preparing the files…","Preparando los archivos…","Préparation des fichiers…"}},
        {"s_build", new[]{"Convertendo o jogo para PC. É a parte demorada; o computador fica ocupado.","Converting the game for PC. This is the long part; the computer will be busy.","Convirtiendo el juego para PC. Es la parte larga; el ordenador estará ocupado.","Conversion du jeu pour PC. C'est l'étape longue ; l'ordinateur sera occupé."}},
        {"s_finish", new[]{"Terminando…","Finishing…","Terminando…","Finalisation…"}},
        {"elapsed", new[]{"Tempo: ","Time: ","Tiempo: ","Temps : "}},
        {"done", new[]{"Instalado.","Installed.","Instalado.","Installé."}},
        {"play", new[]{"Jogar","Play","Jugar","Jouer"}}, {"playing", new[]{"O jogo está aberto","The game is running","El juego está abierto","Le jeu est en cours"}},
        {"glang", new[]{"Idioma do jogo (voz e legenda)","Game language (voices and subtitles)","Idioma del juego (voces y subtítulos)","Langue du jeu"}},
        {"skipintro", new[]{"Pular a abertura (logos)","Skip the opening logos","Saltar los logos iniciales","Passer les logos du début"}},
        {"window", new[]{"Tela cheia","Full screen","Pantalla completa","Plein écran"}},
        {"shortcut", new[]{"Criar atalho na área de trabalho","Create desktop shortcut","Crear acceso directo","Créer un raccourci"}},
        {"shortok", new[]{"Atalho criado na área de trabalho.","Desktop shortcut created.","Acceso directo creado.","Raccourci créé."}},
        {"saves", new[]{"Abrir pasta dos saves","Open saves folder","Abrir carpeta de partidas","Ouvrir les sauvegardes"}},
        {"import", new[]{"Importar saves…","Import saves…","Importar partidas…","Importer des sauvegardes…"}},
        {"importq", new[]{"Escolha a pasta que contém os saves (pastas como BCES00609_INFAMOUS_0).","Choose the folder that holds the saves (folders like BCES00609_INFAMOUS_0).","Elige la carpeta que contiene las partidas (como BCES00609_INFAMOUS_0).","Choisissez le dossier des sauvegardes (comme BCES00609_INFAMOUS_0)."}},
        {"importok", new[]{"Saves importados: ","Saves imported: ","Partidas importadas: ","Sauvegardes importées : "}},
        {"importno", new[]{"Nenhum save do inFamous 1 nessa pasta. Os que já existem aqui não são trocados.","No inFamous 1 save in that folder. Saves already here are not replaced.","No hay partidas de inFamous 1 en esa carpeta. Las que ya existen no se reemplazan.","Aucune sauvegarde d'inFamous 1 dans ce dossier. Celles déjà présentes ne sont pas remplacées."}},
        {"redo", new[]{"Instalar de novo…","Install again…","Instalar de nuevo…","Réinstaller…"}},
        {"tip", new[]{"No jogo: F2 (ou segurar L3+R3 no controle) abre o menu de imagem e desempenho. Para voltar ao launcher quando o atalho abre o jogo direto: segure Shift ao abrir.","In game: F2 (or L3+R3) opens the picture and performance menu. If the shortcut starts the game directly, hold Shift while opening it to get the launcher.","En el juego: F2 (o L3+R3) abre el menú de imagen y rendimiento. Si el acceso directo inicia el juego, mantén Shift al abrirlo para ver el launcher.","En jeu : F2 (ou L3+R3) ouvre le menu image et performances. Si le raccourci lance le jeu, maintenez Maj à l'ouverture pour voir le lanceur."}},
        {"crash", new[]{"O jogo fechou com erro. O registro está em:","The game closed with an error. The log is in:","El juego se cerró con un error. El registro está en:","Le jeu s'est fermé avec une erreur. Le journal est dans :"}},
        {"e_nodisc", new[]{"A pasta do jogo não foi encontrada. O disco está conectado?","The game folder was not found. Is the drive connected?","No se encontró la carpeta del juego. ¿Está conectado el disco?","Dossier du jeu introuvable. Le disque est-il connecté ?"}},
        {"e_pick", new[]{"Escolha primeiro o jogo.","Choose the game first.","Elige primero el juego.","Choisissez d'abord le jeu."}},
        {"e_ascii", new[]{"Escolha uma pasta de instalação sem acentos nem símbolos especiais no caminho.","Choose an install folder without accents or special characters in its path.","Elige una carpeta sin acentos ni símbolos especiales en la ruta.","Choisissez un dossier sans accents ni caractères spéciaux dans le chemin."}},
        {"e_write", new[]{"Não dá para gravar nessa pasta. Escolha outra.","This folder cannot be written to. Choose another one.","No se puede escribir en esa carpeta. Elige otra.","Impossible d'écrire dans ce dossier. Choisissez-en un autre."}},
        {"e_cpu", new[]{"Este processador não tem AVX2, que esta beta exige.","This processor has no AVX2, which this beta requires.","Este procesador no tiene AVX2, necesario para esta beta.","Ce processeur n'a pas AVX2, requis par cette bêta."}},
        {"e_not_found", new[]{"O arquivo ou a pasta do jogo não existe.","The game file or folder does not exist.","El archivo o la carpeta del juego no existe.","Le fichier ou dossier du jeu n'existe pas."}},
        {"e_no_game", new[]{"Não há PS3_GAME\\USRDIR\\EBOOT.BIN nessa pasta.","There is no PS3_GAME\\USRDIR\\EBOOT.BIN in that folder.","No hay PS3_GAME\\USRDIR\\EBOOT.BIN en esa carpeta.","Pas de PS3_GAME\\USRDIR\\EBOOT.BIN dans ce dossier."}},
        {"e_decrypt", new[]{"Não consegui abrir o EBOOT.BIN deste jogo.","This game's EBOOT.BIN could not be opened.","No se pudo abrir el EBOOT.BIN de este juego.","Impossible d'ouvrir l'EBOOT.BIN de ce jeu."}},
        {"e_other_version", new[]{"Esta não é a versão suportada. A beta funciona com o inFamous europeu, com o EBOOT.BIN original do disco. Versão encontrada:","This is not the supported version. The beta works with the European inFamous, with the disc's original EBOOT.BIN. Version found:","Esta versión no es compatible. La beta funciona con el inFamous europeo, con el EBOOT.BIN original del disco. Versión encontrada:","Version non prise en charge. La bêta fonctionne avec l'inFamous européen et l'EBOOT.BIN d'origine du disque. Version trouvée :"}},
        {"e_iso", new[]{"Não consegui abrir a ISO. Ela precisa estar descriptografada.","The ISO could not be opened. It must be a decrypted one.","No se pudo abrir la ISO. Debe estar descifrada.","Impossible d'ouvrir l'ISO. Elle doit être déchiffrée."}},
        {"e_disk", new[]{"Espaço em disco insuficiente. Livre necessário:","Not enough disk space. Free space needed:","Espacio insuficiente en disco. Espacio necesario:","Espace disque insuffisant. Espace requis :"}},
        {"e_download", new[]{"O download do firmware falhou. Tente de novo ou escolha um PS3UPDAT.PUP.","The firmware download failed. Try again or choose a PS3UPDAT.PUP.","La descarga del firmware falló. Inténtalo de nuevo o elige un PS3UPDAT.PUP.","Le téléchargement du firmware a échoué. Réessayez ou choisissez un PS3UPDAT.PUP."}},
        {"e_firmware", new[]{"Não consegui abrir esse firmware.","This firmware file could not be opened.","No se pudo abrir ese firmware.","Impossible d'ouvrir ce firmware."}},
        {"e_build", new[]{"A conversão do jogo parou com erro.","Converting the game stopped with an error.","La conversión del juego se detuvo con un error.","La conversion du jeu s'est arrêtée sur une erreur."}},
        {"e_unexpected", new[]{"Erro inesperado.","Unexpected error.","Error inesperado.","Erreur inattendue."}},
        {"log", new[]{"Registro: ","Log: ","Registro: ","Journal : "}},
        {"quitq", new[]{"A instalação está em andamento. Cancelar?","Setup is still running. Cancel it?","La instalación está en curso. ¿Cancelarla?","L'installation est en cours. L'annuler ?"}},
        {"cancelled", new[]{"Instalação cancelada.","Setup cancelled.","Instalación cancelada.","Installation annulée."}},
    };
    public static string _(string k) { string[] v; return D.TryGetValue(k, out v) ? v[L] : k; }
    public static bool Has(string k) { return D.ContainsKey(k); }
    public static void Set(string c) { int i = Array.IndexOf(Codes, c); if (i >= 0) L = i; }
    public static string Host() { string h = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName; return Array.IndexOf(Codes, h) >= 0 ? h : "en"; }
}

class Sub : Stream {                                              // the zip at the end of the setup exe
    readonly Stream s; readonly long o, n; long p; public Sub(Stream s, long o, long n) { this.s = s; this.o = o; this.n = n; }
    public override bool CanRead { get { return true; } } public override bool CanSeek { get { return true; } } public override bool CanWrite { get { return false; } }
    public override long Length { get { return n; } } public override long Position { get { return p; } set { p = value; } } public override void Flush() { }
    public override int Read(byte[] b, int off, int c) { if (p >= n) return 0; s.Position = o + p; int r = s.Read(b, off, (int)Math.Min(c, n - p)); p += r; return r; }
    public override long Seek(long d, SeekOrigin w) { p = w == SeekOrigin.Begin ? d : w == SeekOrigin.Current ? p + d : n + d; return p; }
    public override void SetLength(long v) { throw new NotSupportedException(); } public override void Write(byte[] b, int o2, int c) { throw new NotSupportedException(); }
}

class Ini {                                                       // KEY=value, other lines kept
    readonly string f; readonly List<string> l = new List<string>(); public Ini(string f) { this.f = f; if (File.Exists(f)) l.AddRange(File.ReadAllLines(f)); }
    public string Get(string k, string d) { foreach (string s in l) if (s.StartsWith(k + "=")) return s.Substring(k.Length + 1).Trim(); return d; }
    public void Set(string k, string v) { int i = l.FindIndex(s => s.StartsWith(k + "=")); if (i >= 0) l[i] = k + "=" + v; else l.Add(k + "=" + v); Directory.CreateDirectory(Path.GetDirectoryName(f)); File.WriteAllLines(f, l.ToArray(), new UTF8Encoding(false)); }
}

static class Game {
    public static string Root = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
    public static string App { get { return Path.Combine(Root, "app"); } } public static string User { get { return Path.Combine(Root, "user"); } }
    public static string Exe { get { return Path.Combine(App, "play", "Infamous2Recomp.exe"); } }
    public static string SaveDir { get { return Path.Combine(User, "gamedata", "dev_hdd0", "home", "00000001", "savedata"); } }
    public static Ini Cfg() { return new Ini(Path.Combine(User, "launcher.ini")); } public static Ini Settings() { return new Ini(Path.Combine(User, "settings.ini")); }
    public static string Disc() { string j = Path.Combine(App, "install.json"); if (!File.Exists(j)) return null; object d; return ((Dictionary<string, object>)new System.Web.Script.Serialization.JavaScriptSerializer().DeserializeObject(File.ReadAllText(j, Encoding.UTF8))).TryGetValue("disc", out d) ? (string)d : null; }
    public static bool Installed { get { return File.Exists(Exe) && File.Exists(Path.Combine(App, "play", "Infamous2Game.dll")) && Disc() != null; } }
    // name of the disc's voice archive, the engine's code, the label
    public static readonly string[][] Langs = { new[]{"english","en","English"}, new[]{"portuguese","pt-pt","Português (Portugal)"}, new[]{"spanish","es-es","Español"}, new[]{"french","fr","Français"}, new[]{"german","de","Deutsch"}, new[]{"italian","it","Italiano"}, new[]{"dutch","nl","Nederlands"}, new[]{"polish","pl","Polski"}, new[]{"russian","ru","Русский"} };
    // BCES00609 carries nine voice archives but its program takes only these three (tested 29/12: the others come up in English)
    static bool Takes(string l) { try { if (!File.ReadAllText(Path.Combine(App, "install.json")).Contains("BCES00609")) return true; } catch { } return l == "english" || l == "portuguese" || l == "russian"; }
    public static List<string[]> DiscLangs() { string d = Disc(); var r = Langs.Where(x => d != null && Takes(x[0]) && File.Exists(Path.Combine(d, @"PS3_GAME\USRDIR\dialog\archive", x[0] + ".psarc"))).ToList(); return r.Count > 0 ? r : Langs.Take(1).ToList(); }
    public static void FirstSettings() {
        string f = Path.Combine(User, "settings.ini"); if (File.Exists(f)) return; Directory.CreateDirectory(User);
        string want = new[]{"pt-pt","en","es-es","fr"}[T.L]; if (!DiscLangs().Any(x => x[1] == want)) want = "en";
        File.WriteAllText(f, "# inFamous 1 (PC): settings of the in-game menu (F2, or hold L3+R3)\r\nPS3RECOMP_VK_FULLSCREEN=1\r\nPS3RECOMP_AA=smaa\r\nPS3RECOMP_FRAMEGEN=0\r\nPS3_OVERLAY_THEME=hero\r\nPS3_LANG=" + want + "\r\n", new UTF8Encoding(false));
    }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct SI { public int cb; public string a, b, c; public int x, y, w, h, cx, cy, fa, fl; public short sw, r2; public IntPtr r3, i, o, e; }
    [StructLayout(LayoutKind.Sequential)] struct PI { public IntPtr hp, ht; public int pid, tid; }
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr a, IntPtr b, bool inh, uint fl, string env, string dir, ref SI si, out PI pi);
    [DllImport("kernel32")] static extern bool SetHandleInformation(IntPtr h, int m, int f); [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32")] public static extern bool IsProcessorFeaturePresent(int f);
    public static Process Start(out string logs) {
        string u = User, disc = Disc(); logs = Path.Combine(u, "logs", DateTime.Now.ToString("yyyyMMdd-HHmmss")); if (disc == null || !File.Exists(Path.Combine(disc, @"PS3_GAME\USRDIR\EBOOT.BIN"))) throw new Exception(T._("e_nodisc") + "\n" + disc);
        FirstSettings(); foreach (string d in new[]{ logs, SaveDir, Path.Combine(u, @"dev_hdd0\game") }) Directory.CreateDirectory(d);
        foreach (string old in Directory.GetDirectories(Path.Combine(u, "logs")).OrderByDescending(x => x).Skip(10)) try { Directory.Delete(old, true); } catch { }
        int n = Environment.ProcessorCount; var v = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (System.Collections.DictionaryEntry e in Environment.GetEnvironmentVariables()) { string k = (string)e.Key; if (!k.StartsWith("PS3") && !k.StartsWith("SPU") && !k.StartsWith("GCM_") && !k.StartsWith("PORT_")) v[k] = (string)e.Value; }
        string fixedVars = "PS3_TITLE=inFamous;PS3_PORT_NAME=inFamous;PS3_DISCORD=0;GCM_SEMA_ACQUIRE=1;GCM_SEMA_ACQUIRE_MS=200;GCM_PARK_GRACE_MS=1000;PS3RECOMP_VK_WINDOW=1;PS3RECOMP_VK_GUEST_PROGRAMS=1;PS3_VERBOSE=0;SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0;" +
            "PS3_NATIVE_JOBS=0;PS3_NATIVE_CULL=0;PS3_NATIVE_ANIM=0;PS3_D=0;PS3_PC_RTHREAD=0;PS3_GCLOCK_CARRY=0;PS3_MOVIE_SKIP=0;PS3_SPU_NATIVE=1;SPU_SN_DEFER=16;PS3_NATIVE_JOBS1=1;PS3_NATIVE_JOBS1_STATS=1;PS3_NATIVE_JOBS1_LOG=1;" +
            "PS3_SOUND_CORE=1;PS3_UP_CAMERA=c260;PS3_ASPECT_HUD_AFTER=56b69a2acc7664b4;PS3RECOMP_UP_SELF=7;PS3RECOMP_UP_FSR2_REACT=0x05,0.6,0.3;PS3_COH_WALK_LEAN=1;PS3_JOBS1_WAKE_CHAIN=1;PS3_D1_PW=0;PS3_RSX_SPLIT=1";   // the game's own questions and save list are shown to the player (never answered for them)
        foreach (string s in fixedVars.Split(';')) { int i = s.IndexOf('='); v[s.Substring(0, i)] = s.Substring(i + 1); }
        v["PS3_NATIVE_JOBS1_THREADS"] = (n >= 12 ? 7 : n >= 8 ? 4 : 3).ToString(); v["PS3_VFS_ROOT"] = disc; v["PS3_HDD0_ROOT"] = Path.Combine(u, "dev_hdd0"); v["PS3_DEV_FLASH"] = Path.Combine(App, @"game\dev_flash");
        v["PS3_GAMEDATA_ROOT"] = Path.Combine(u, "gamedata"); v["PS3_OVERLAY_INI"] = Path.Combine(u, "settings.ini"); v["PS3RECOMP_VK_SHADER_CACHE"] = Path.Combine(u, "shader_cache");
        if (Settings().Get("PS3_SKIP_INTRO", "0") == "1") v["PS3_FS_HIDE"] = "splash_europe.bik;splash_america.bik;splash_asia.bik";   // the logo film
        string xf = Path.Combine(u, "extra.env"); if (File.Exists(xf)) foreach (string s in File.ReadAllLines(xf)) { int i = s.IndexOf('='); if (i > 0 && s[0] != '#') v[s.Substring(0, i)] = s.Substring(i + 1); }   // tests
        string env = string.Concat(v.Select(x => x.Key + "=" + x.Value + "\0")) + "\0";
        using (var fo = new FileStream(Path.Combine(logs, "stdout.log"), FileMode.Create, FileAccess.Write, FileShare.ReadWrite)) using (var fe = new FileStream(Path.Combine(logs, "stderr.log"), FileMode.Create, FileAccess.Write, FileShare.ReadWrite)) {
            var si = new SI(); si.cb = Marshal.SizeOf(typeof(SI)); si.fl = 0x100; si.o = fo.SafeFileHandle.DangerousGetHandle(); si.e = fe.SafeFileHandle.DangerousGetHandle(); SetHandleInformation(si.o, 1, 1); SetHandleInformation(si.e, 1, 1); PI pi;
            var cmd = new StringBuilder("\"" + Exe + "\" \"" + Path.Combine(App, @"eboot\EBOOT_inf1.elf") + "\"");
            if (!CreateProcessW(Exe, cmd, IntPtr.Zero, IntPtr.Zero, true, 0x08000400, env, Path.GetDirectoryName(Exe), ref si, out pi)) throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            var p = Process.GetProcessById(pi.pid); IntPtr keep = p.Handle; CloseHandle(pi.ht); CloseHandle(pi.hp); return p;
        }
    }
    // 0 = closed normally; a killed game (Task Manager: 1, -1) is no error either. Windows' own exception codes are, and abort() (3)
    public static bool Crashed(int c, string logs) { try { File.WriteAllText(Path.Combine(logs, "exit.txt"), "0x" + c.ToString("X8")); } catch { } uint u = (uint)c; return c == 3 || (u >= 0xC0000000 && u < 0xC1000000 && u != 0xC000013A); }
    public static bool Running() { foreach (Process p in Process.GetProcessesByName("Infamous2Recomp")) try { if (string.Equals(p.MainModule.FileName, Exe, StringComparison.OrdinalIgnoreCase)) return true; } catch { } return false; }
    public static void Shortcut() {
        dynamic sh = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell")); string exe = Path.Combine(Root, "inFamous 1.exe");
        dynamic l = sh.CreateShortcut(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "inFamous 1.lnk")); l.TargetPath = exe; l.WorkingDirectory = Root; l.IconLocation = (File.Exists(Ico) ? Ico : exe) + ",0"; l.Description = "inFamous 1 (PC)"; l.Save();
    }
    // The game's own logo (the player's PS3_GAME ICON0.PNG, as the inFAMOUS 2 port does) as the icon of the game, the shortcut and this window
    public static string Ico { get { return Path.Combine(App, "play", "logo.ico"); } } public static string Png { get { return Path.Combine(App, "play", "logo.png"); } }
    // the launcher's background: the picture on the player's own disc (PS3_GAME\PIC1.PNG); it is not in the setup file
    public static string Art { get { return Path.Combine(App, "play", "fundo.png"); } }
    public static string FindArt(string from) { try { if (File.Exists(Art)) return Art; foreach (string d in new[]{ from, Disc() }) { if (string.IsNullOrEmpty(d)) continue; string q = File.Exists(d) ? Path.GetDirectoryName(d) : d; for (int i = 0; i < 4 && q != null; i++, q = Path.GetDirectoryName(q)) foreach (string t in new[]{ @"PS3_GAME\PIC1.PNG", "PIC1.PNG" }) if (File.Exists(Path.Combine(q, t))) return Path.Combine(q, t); } } catch { } return null; }
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr BeginUpdateResourceW(string f, bool del); [DllImport("kernel32", SetLastError = true)] static extern bool UpdateResourceW(IntPtr h, IntPtr t, IntPtr n, ushort l, byte[] d, int c); [DllImport("kernel32", SetLastError = true)] static extern bool EndUpdateResourceW(IntPtr h, bool discard);
    [DllImport("shell32")] static extern void SHChangeNotify(int e, int f, IntPtr a, IntPtr b);
    public static void MakeIcon() {
        try { string art = Path.Combine(Disc(), @"PS3_GAME\PIC1.PNG"); if (File.Exists(art)) { File.Copy(art, Art, true); File.SetAttributes(Art, FileAttributes.Normal); } } catch { }
        string src = Path.Combine(Disc(), @"PS3_GAME\ICON0.PNG"); if (!File.Exists(src)) return; var im = new List<byte[]>(); int[] sz = { 256, 128, 64, 48, 32, 24, 16 };
        using (var a = Image.FromFile(src)) foreach (int n in sz) using (var b = new Bitmap(n, n, System.Drawing.Imaging.PixelFormat.Format32bppArgb)) { using (var g = Graphics.FromImage(b)) { g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.PixelOffsetMode = PixelOffsetMode.HighQuality; if (n <= 32 && a.Width == 320 && a.Height == 176) { g.Clear(Color.Black); int oh = n - 2, ow = (int)Math.Round(oh * 34.0 / 60); g.DrawImage(a, new Rectangle((n - ow) / 2, 1, ow, oh), new Rectangle(195, 58, 34, 60), GraphicsUnit.Pixel); }   /* taskbar sizes: the logo's own O with Cole in it (the whole logo is a smudge there) */
                else { int h = (int)Math.Round(n * (double)a.Height / a.Width); g.DrawImage(a, 0, (n - h) / 2, n, h); } } using (var m = new MemoryStream()) { b.Save(m, System.Drawing.Imaging.ImageFormat.Png); im.Add(m.ToArray()); } }
        File.Copy(src, Png, true); File.SetAttributes(Png, FileAttributes.Normal); Func<bool, byte[]> dir = file => { using (var m = new MemoryStream()) using (var w = new BinaryWriter(m)) { w.Write((ushort)0); w.Write((ushort)1); w.Write((ushort)sz.Length); int off = 6 + 16 * sz.Length;
            for (int i = 0; i < sz.Length; i++) { byte q = (byte)(sz[i] == 256 ? 0 : sz[i]); w.Write(q); w.Write(q); w.Write((ushort)0); w.Write((ushort)1); w.Write((ushort)32); w.Write(im[i].Length); if (file) { w.Write(off); off += im[i].Length; } else w.Write((ushort)(i + 1)); } if (file) foreach (var d in im) w.Write(d); w.Flush(); return m.ToArray(); } };
        File.WriteAllBytes(Ico, dir(true)); IntPtr u = BeginUpdateResourceW(Exe, false); if (u == IntPtr.Zero) return; bool ok = true; for (int i = 0; i < sz.Length; i++) ok &= UpdateResourceW(u, (IntPtr)3, (IntPtr)(i + 1), 1033, im[i], im[i].Length);
        var gd = dir(false); ok &= UpdateResourceW(u, (IntPtr)14, (IntPtr)1, 1033, gd, gd.Length); EndUpdateResourceW(u, !ok); SHChangeNotify(0x08000000, 0, IntPtr.Zero, IntPtr.Zero);
    }
    public static int Import(string from) {                       // never over a save that is already here
        int n = 0; var c = Directory.GetDirectories(from).ToList(); c.Add(from); foreach (string sub in new[]{ "savedata", @"dev_hdd0\home\00000001\savedata" }) if (Directory.Exists(Path.Combine(from, sub))) c.AddRange(Directory.GetDirectories(Path.Combine(from, sub)));
        foreach (string d in c) { string b = Path.GetFileName(d); if (b.IndexOf("_INFAMOUS_", StringComparison.OrdinalIgnoreCase) < 0) continue; string t = Path.Combine(SaveDir, b); if (Directory.Exists(t) || string.Equals(d, t, StringComparison.OrdinalIgnoreCase)) continue;
            Directory.CreateDirectory(t); foreach (string f in Directory.GetFiles(d)) File.Copy(f, Path.Combine(t, Path.GetFileName(f))); n++; }
        return n;
    }
}

class Installer {                                                 // extraction (setup exe) + app\instalar.py
    public Action<double> Pct = x => { }; public Action<string> Step = x => { }; public string Err, Detail = ""; public volatile bool Stop; Process p; static readonly byte[] Magic = Encoding.ASCII.GetBytes("INF1BETA");
    public static string Self { get { return Assembly.GetExecutingAssembly().Location; } }
    public static long Payload(out long off) { off = 0; using (var f = File.OpenRead(Self)) { if (f.Length < 32) return 0; f.Position = f.Length - 16; var b = new byte[16]; f.Read(b, 0, 16); if (!b.Skip(8).SequenceEqual(Magic)) return 0; long n = BitConverter.ToInt64(b, 0); off = f.Length - 16 - n; return n; } }
    public static bool IsSetup { get { long o; return Payload(out o) > 0; } }
    void Extract(string dest) {
        long off, n = Payload(out off); if (n == 0) return; Step("s_extract"); string full = Path.GetFullPath(dest) + "\\";
        using (var f = File.OpenRead(Self)) using (var z = new ZipArchive(new Sub(f, off, n), ZipArchiveMode.Read)) { long tot = Math.Max(1, z.Entries.Sum(e => e.Length)), done = 0;
            foreach (var e in z.Entries) { if (Stop) return; string t = Path.GetFullPath(Path.Combine(dest, e.FullName)); if (!t.StartsWith(full, StringComparison.OrdinalIgnoreCase)) throw new Exception(e.FullName); if (e.FullName.EndsWith("/")) { Directory.CreateDirectory(t); continue; } Directory.CreateDirectory(Path.GetDirectoryName(t)); e.ExtractToFile(t, true); done += e.Length; Pct(4.0 * done / tot); } }
    }
    static string Q(string s) { return "\"" + s.TrimEnd('\\') + "\""; }
    public bool Run(string dest, string game, string pup, bool copy) {
        try {
            if (!Game.IsProcessorFeaturePresent(40)) { Err = "cpu"; return false; }
            Extract(dest); if (Stop) return false; Game.Root = dest.TrimEnd('\\'); double lo = IsSetup ? 4 : 0;
            var si = new ProcessStartInfo(Path.Combine(Game.App, @"python\python.exe"), "-I -X utf8 " + Q(Path.Combine(Game.App, "instalar.py")) + " install --clean --game " + Q(game) + (pup != "" ? " --pup " + Q(pup) : "") + (copy ? " --copy" : "")) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, StandardOutputEncoding = Encoding.UTF8, WorkingDirectory = Game.App };
            p = Process.Start(si); try { p.PriorityClass = ProcessPriorityClass.BelowNormal; } catch { } string s; bool ok = false;
            while ((s = p.StandardOutput.ReadLine()) != null) {
                if (s.StartsWith("@PCT ")) Pct(lo + (100 - lo) / 100 * double.Parse(s.Substring(5), System.Globalization.CultureInfo.InvariantCulture));
                else if (s.StartsWith("@STEP ")) Step("s_" + s.Split(' ')[3]); else if (s.StartsWith("@ERR ")) { var a = s.Split(new[]{' '}, 3); Err = a[1]; Detail = a.Length > 2 ? a[2] : ""; } else if (s == "@DONE") ok = true;
            }
            p.WaitForExit(); if (Stop) return false; if (!ok && Err == null) Err = "unexpected"; if (ok) try { Game.MakeIcon(); } catch { } return ok;
        } catch (UnauthorizedAccessException) { Err = "write"; return false; } catch (Exception e) { Err = "unexpected"; Detail = e.Message; return false; }
    }
    public void Cancel() { Stop = true; if (p != null) try { if (!p.HasExited) Process.Start(new ProcessStartInfo("taskkill", "/PID " + p.Id + " /T /F") { UseShellExecute = false, CreateNoWindow = true }).WaitForExit(); } catch { } }
}

class Btn : Button { public bool Main; bool over; public Btn() { SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true); FlatStyle = FlatStyle.Flat; Cursor = Cursors.Hand; }
    protected override void OnMouseEnter(EventArgs e) { over = true; Invalidate(); base.OnMouseEnter(e); } protected override void OnMouseLeave(EventArgs e) { over = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnPaint(PaintEventArgs e) { var g = e.Graphics; F.Under(this, g); g.SmoothingMode = SmoothingMode.AntiAlias; var r = new Rectangle(1, 1, Width - 3, Height - 3);
        using (var p = F.Round(r, Math.Max(4, Height / 9))) {
            if (Main && Enabled) using (var b = new LinearGradientBrush(new Rectangle(0, 0, Width, Height), over ? Color.FromArgb(120, 214, 255) : Color.FromArgb(74, 190, 255), over ? Color.FromArgb(40, 150, 240) : Color.FromArgb(18, 118, 214), 90f)) g.FillPath(b, p);
            else using (var b = new SolidBrush(over && Enabled ? Color.FromArgb(215, 44, 74, 104) : Color.FromArgb(190, 24, 28, 38))) g.FillPath(b, p);
            using (var q = new Pen(Focused ? Color.FromArgb(190, 232, 255) : Main && Enabled ? Color.FromArgb(150, 220, 255) : Color.FromArgb(over ? 220 : 110, 110, 160, 205), Focused ? 2f : 1f)) g.DrawPath(q, p); }
        TextRenderer.DrawText(g, Text, Font, ClientRectangle, !Enabled ? Color.Gray : Main ? Color.FromArgb(4, 16, 30) : Color.WhiteSmoke, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix); } }
class Bar : Control { double v; public Bar() { DoubleBuffered = true; } public double Value { get { return v; } set { v = Math.Max(0, Math.Min(100, value)); Invalidate(); } }
    protected override void OnPaint(PaintEventArgs e) { var g = e.Graphics; F.Under(this, g); g.SmoothingMode = SmoothingMode.AntiAlias; using (var p = F.Round(new Rectangle(0, 0, Width - 1, Height - 1), Height / 2)) using (var b = new SolidBrush(Color.FromArgb(200, 46, 50, 60))) g.FillPath(b, p);
        int w = (int)((Width - 1) * v / 100); if (w >= Height) using (var p = F.Round(new Rectangle(0, 0, w, Height - 1), Height / 2)) using (var b = new LinearGradientBrush(new Rectangle(0, 0, Width, Height), Color.FromArgb(24, 120, 220), Color.FromArgb(150, 226, 255), 0f)) g.FillPath(b, p); } }
class Cmb : ComboBox { [DllImport("user32")] static extern IntPtr GetWindowDC(IntPtr h); [DllImport("user32")] static extern int ReleaseDC(IntPtr h, IntPtr d);   // dark frame and arrow in place of the system's white ones
    protected override void WndProc(ref Message m) { base.WndProc(ref m); if (m.Msg != 0xF && m.Msg != 0x85) return; IntPtr d = GetWindowDC(Handle); if (d == IntPtr.Zero) return;
        using (var g = Graphics.FromHdc(d)) { int w = Width, h = Height, a = SystemInformation.VerticalScrollBarWidth + 2; using (var b = new SolidBrush(BackColor)) g.FillRectangle(b, w - a, 1, a - 1, h - 2); using (var q = new Pen(BackColor, 2)) g.DrawRectangle(q, 2, 2, w - 4, h - 4); using (var q = new Pen(Focused ? Color.FromArgb(150, 220, 255) : Color.FromArgb(76, 104, 132))) g.DrawRectangle(q, 0, 0, w - 1, h - 1);
            g.SmoothingMode = SmoothingMode.AntiAlias; float x = w - a / 2f - 2, y = h / 2f, z = h / 8f; using (var q = new Pen(Color.FromArgb(200, 215, 230), Math.Max(1.5f, h / 18f))) g.DrawLines(q, new[]{ new PointF(x - z, y - z / 2), new PointF(x, y + z / 2), new PointF(x + z, y - z / 2) }); }
        ReleaseDC(Handle, d); } }
class Pane : Panel { public Pane() { DoubleBuffered = true; } protected override void OnPaintBackground(PaintEventArgs e) { F.Under(this, e.Graphics); } }

class F : Form {
    readonly float k; readonly Panel body = new Pane(); static Bitmap back; string backKey = ""; Installer ins; Process game; string glogs; string page = ""; readonly System.Windows.Forms.Timer tm = new System.Windows.Forms.Timer(); DateTime t0; Label lStep, lTime, lNote; Bar bar; Btn bPlay;
    string game_ = "", pup = "", dest; bool copy, shortc = true, direct, fwOwn;
    static readonly Color BG = Color.FromArgb(20, 22, 28), FG = Color.WhiteSmoke, DIM = Color.FromArgb(166, 172, 184), BOX = Color.FromArgb(36, 39, 48);
    int S(double x) { return (int)Math.Round(x * k); }
    public static GraphicsPath Round(Rectangle r, int q) { var p = new GraphicsPath(); int d = Math.Max(2, q * 2); p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.Right - d, r.Y, d, d, 270, 90); p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90); p.AddArc(r.X, r.Bottom - d, d, d, 90, 90); p.CloseFigure(); return p; }
    [DllImport("dwmapi")] static extern int DwmSetWindowAttribute(IntPtr h, int a, ref int v, int n);
    public F(bool install) {
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) k = g.DpiX / 96f; AutoScaleMode = AutoScaleMode.None; Text = "inFamous 1"; BackColor = BG; ForeColor = FG; Font = new Font("Segoe UI", 10f); FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen; ClientSize = new Size(S(960), S(540)); DoubleBuffered = true;
        Logo(); dest = Installer.IsSetup ? BestDest() : Game.Root; body.SetBounds(0, S(104), S(960), S(436)); body.BackColor = BG; Controls.Add(body);
        var cb = Combo(T.Names, T.L); cb.SetBounds(S(764), S(22), S(172), S(28)); cb.AccessibleName = T._("uilang"); cb.SelectedIndexChanged += (a, b) => { T.L = cb.SelectedIndex; if (!Installer.IsSetup || Game.Installed) Game.Cfg().Set("ui", T.Codes[T.L]); Invalidate(); if (page == "run") lStep.Text = T._((string)lStep.Tag); else Show_(page); }; Controls.Add(cb);
        tm.Interval = 500; tm.Tick += Tick; tm.Start(); direct = Game.Cfg().Get("start", "launcher") == "game"; Show_(install ? "install" : "main");
        FormClosing += (a, b) => { if (page == "run") { if (MessageBox.Show(this, T._("quitq"), Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes) ins.Cancel(); else b.Cancel = true; } };
        HandleCreated += (a, b) => { int one = 1; try { DwmSetWindowAttribute(Handle, 20, ref one, 4); } catch { } };
    }
    void Logo() { try { Icon = File.Exists(Game.Ico) ? new Icon(Game.Ico) : Icon.ExtractAssociatedIcon(Installer.Self); } catch { } }
    static string BestDest() { try { var d = DriveInfo.GetDrives().Where(x => x.IsReady && x.DriveType == DriveType.Fixed).OrderByDescending(x => x.AvailableFreeSpace).First(); return Path.Combine(d.Name, "Games", "inFamous 1"); } catch { return @"C:\Games\inFamous 1"; } }
    // the whole window's background in one picture; every control draws its own piece of it
    public static void Under(Control c, Graphics g) { var f = c.FindForm(); if (back == null || f == null) { g.Clear(BG); return; } Point o = f.PointToClient(c.PointToScreen(Point.Empty)); var r = c.ClientRectangle; g.DrawImage(back, r, new Rectangle(o.X, o.Y, r.Width, r.Height), GraphicsUnit.Pixel); }
    void Back() {
        string art = Game.FindArt(game_); string key = page + "|" + art; if (back != null && key == backKey) return; backKey = key; int w = ClientSize.Width, h = ClientSize.Height; var bm = new Bitmap(w, h, System.Drawing.Imaging.PixelFormat.Format24bppRgb);
        using (var g = Graphics.FromImage(bm)) { g.Clear(Color.FromArgb(8, 9, 13)); g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.PixelOffsetMode = PixelOffsetMode.HighQuality; bool has = false;
            if (art != null) try { using (var im = Image.FromStream(new MemoryStream(File.ReadAllBytes(art)))) { double z = Math.Max(w / (double)im.Width, h / (double)im.Height); int iw = (int)Math.Ceiling(im.Width * z), ih = (int)Math.Ceiling(im.Height * z); g.DrawImage(im, w - iw, (h - ih) / 2, iw, ih); has = true; } } catch { }
            if (!has) using (var b = new LinearGradientBrush(new Rectangle(0, 0, w, h), Color.FromArgb(10, 14, 24), Color.FromArgb(24, 52, 84), 20f)) g.FillRectangle(b, 0, 0, w, h);
            if (page == "main") using (var b = new LinearGradientBrush(new Rectangle(0, 0, S(620), h), Color.FromArgb(150, 4, 6, 10), Color.FromArgb(0, 4, 6, 10), 0f)) g.FillRectangle(b, 0, 0, S(619), h);
            else { g.SmoothingMode = SmoothingMode.AntiAlias; using (var b = new SolidBrush(Color.FromArgb(has ? 130 : 60, 4, 6, 10))) g.FillRectangle(b, 0, 0, w, h); using (var pa = Round(new Rectangle(S(20), S(104), S(752), S(424)), S(8))) using (var b = new SolidBrush(Color.FromArgb(170, 10, 13, 20))) g.FillPath(b, pa); }
            using (var b = new LinearGradientBrush(new Rectangle(0, 0, w, 3), Color.FromArgb(74, 190, 255), Color.FromArgb(0, 74, 190, 255), 0f)) g.FillRectangle(b, 0, 0, w, Math.Max(2, S(2)));
            using (var s = File.Exists(Game.Png) ? File.OpenRead(Game.Png) : Assembly.GetExecutingAssembly().GetManifestResourceStream("logo.png")) using (var im = Image.FromStream(s)) { int lh = S(im.Width > im.Height ? 88 : 72), lw = lh * im.Width / im.Height; g.DrawImage(im, S(24), S(10), lw, lh); logoRight = S(24) + lw; }
        } var old = back; back = bm; if (old != null) old.Dispose();
    }
    int logoRight;
    protected override void OnPaintBackground(PaintEventArgs e) { if (back == null) base.OnPaintBackground(e); else e.Graphics.DrawImageUnscaled(back, 0, 0); }
    protected override void OnPaint(PaintEventArgs e) { TextRenderer.DrawText(e.Graphics, T._("beta"), Font, new Point(logoRight + S(12), S(62)), Color.FromArgb(200, 208, 220)); }
    ComboBox Combo(string[] items, int sel) { ComboBox c = new Cmb { DropDownStyle = ComboBoxStyle.DropDownList, FlatStyle = FlatStyle.Flat, BackColor = BOX, ForeColor = FG }; c.Items.AddRange(items); c.SelectedIndex = Math.Max(0, sel); c.DrawMode = DrawMode.OwnerDrawFixed; c.ItemHeight = S(20);
        c.DrawItem += (o, e) => { bool on = (e.State & DrawItemState.Selected) != 0 && (e.State & DrawItemState.ComboBoxEdit) == 0; using (var b = new SolidBrush(on ? Color.FromArgb(38, 110, 160) : BOX)) e.Graphics.FillRectangle(b, e.Bounds); if (e.Index >= 0) TextRenderer.DrawText(e.Graphics, (string)c.Items[e.Index], c.Font, e.Bounds, FG, TextFormatFlags.VerticalCenter | TextFormatFlags.Left); }; return c; }
    T_ Add<T_>(T_ c, double x, double y, double w, double h) where T_ : Control { c.SetBounds(S(x), S(y), S(w), S(h)); body.Controls.Add(c); return c; }
    Label Lab(string t, double x, double y, double w, double h, bool dim) { return Add(new Label { Text = t, ForeColor = dim ? DIM : FG, AutoSize = false, UseMnemonic = false, BackColor = Color.Transparent }, x, y, w, h); }
    Btn But(string t, double x, double y, double w, double h, bool main, Action a) { var b = Add(new Btn { Text = t, Main = main, UseMnemonic = false }, x, y, w, h); if (main) b.Font = new Font("Segoe UI Semibold", h > 50 ? 16f : 11f); b.Click += (s, e) => { try { a(); } catch (Exception x2) { MessageBox.Show(this, x2.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning); } }; return b; }
    TextBox Txt(string t, double x, double y, double w, Action<string> set) { var b = Add(new TextBox { Text = t, BackColor = BOX, ForeColor = FG, BorderStyle = BorderStyle.FixedSingle }, x, y, w, 27); b.TextChanged += (s, e) => set(b.Text.Trim().Trim('"')); return b; }
    CheckBox Chk(string t, bool v, double x, double y, double w, Action<bool> set) { var c = Add(new CheckBox { Text = t, Checked = v, UseMnemonic = false, BackColor = Color.Transparent }, x, y, w, 26); c.CheckedChanged += (s, e) => set(c.Checked); return c; }
    string PickDir(string cur) { using (var d = new FolderBrowserDialog { ShowNewFolderButton = true, SelectedPath = Directory.Exists(cur) ? cur : "" }) return d.ShowDialog(this) == DialogResult.OK ? d.SelectedPath : null; }
    string PickFile(string flt) { using (var d = new OpenFileDialog { Filter = flt, CheckFileExists = true }) return d.ShowDialog(this) == DialogResult.OK ? d.FileName : null; }
    ComboBox Mode(double x, double y, double w, bool save) { var c = Add(Combo(new[]{ T._("m_launcher"), T._("m_game") }, direct ? 1 : 0), x, y, w, 28); c.SelectedIndexChanged += (s, e) => { direct = c.SelectedIndex == 1; if (save) Game.Cfg().Set("start", direct ? "game" : "launcher"); }; return c; }
    void Show_(string p) {
        page = p; Back(); body.SuspendLayout(); foreach (Control c in body.Controls.Cast<Control>().ToArray()) { body.Controls.Remove(c); c.Dispose(); } lNote = null; bPlay = null; bar = null;
        if (p == "install") {
            Lab(T._("i_intro"), 24, 2, 712, 24, true); Lab(T._("i_game"), 24, 34, 712, 22, false); var g = Txt(game_, 24, 58, 500, s => { game_ = s; string k0 = backKey; Back(); if (k0 != backKey) { Invalidate(true); } });
            But(T._("folder"), 534, 57, 97, 29, false, () => { string r = PickDir(game_); if (r != null) g.Text = r; }); But(T._("file"), 639, 57, 97, 29, false, () => { string r = PickFile("EBOOT.BIN, ISO|EBOOT.BIN;*.iso"); if (r != null) g.Text = r; });
            Lab(T._("i_fwhow"), 24, 100, 712, 22, false); TextBox f = null;
            var cf = Chk(T._("i_fwown"), pup != "" || fwOwn, 24, 126, 330, v => { fwOwn = v; if (!v) pup = ""; Show_("install"); });
            if (cf.Checked) { f = Txt(pup, 360, 126, 270, s => pup = s); But(T._("file"), 639, 125, 97, 29, false, () => { string r = PickFile("PS3UPDAT.PUP|*.PUP"); if (r != null) f.Text = r; }); }
            if (Installer.IsSetup) { Lab(T._("i_dest"), 24, 166, 712, 22, false); var d = Txt(dest, 24, 190, 605, s => dest = s); But(T._("folder"), 639, 189, 97, 29, false, () => { string r = PickDir(dest); if (r != null) d.Text = Directory.EnumerateFileSystemEntries(r).Any() ? Path.Combine(r, "inFamous 1") : r; }); }
            Chk(T._("i_copy"), copy, 24, 236, 712, v => copy = v); Chk(T._("i_short"), shortc, 24, 268, 712, v => shortc = v); Lab(T._("i_mode"), 24, 307, 176, 24, false); Mode(206, 303, 240, false);
            But(T._("i_go"), 536, 388, 200, 46, true, Go); if (Game.Installed) But(T._("back"), 24, 392, 130, 38, false, () => Show_("main"));
        } else if (p == "run") {
            lStep = Lab(T._("s_check"), 24, 120, 712, 50, false); lStep.Font = new Font("Segoe UI", 12f); lStep.Tag = "s_check"; bar = Add(new Bar(), 24, 180, 712, 18); lTime = Lab("", 24, 208, 712, 24, true); But(T._("cancel"), 606, 388, 130, 38, false, Close);
        } else {
            const double X = 32, W = 420, H2 = 206, X2 = 246; var st = Game.Settings(); var ls = Game.DiscLangs(); bPlay = But(T._("play"), X, 8, W, 66, true, Play); bPlay.Font = new Font("Segoe UI Semibold", 17f);
            Lab(T._("glang"), X, 90, H2, 20, false); var gl = Add(Combo(ls.Select(x => x[2]).ToArray(), ls.FindIndex(x => x[1] == st.Get("PS3_LANG", "en"))), X, 112, H2, 28); gl.SelectedIndexChanged += (s, e) => Game.Settings().Set("PS3_LANG", ls[gl.SelectedIndex][1]);
            Lab(T._("i_mode"), X2, 90, H2, 20, false); Mode(X2, 112, H2, true); Chk(T._("window"), st.Get("PS3RECOMP_VK_FULLSCREEN", "1") != "0", X, 152, H2, v => Game.Settings().Set("PS3RECOMP_VK_FULLSCREEN", v ? "1" : "0")); Chk("VSync", st.Get("PS3RECOMP_VK_PRESENT", "mailbox") == "fifo", X2, 152, H2, v => Game.Settings().Set("PS3RECOMP_VK_PRESENT", v ? "fifo" : "immediate")); Chk(T._("skipintro"), st.Get("PS3_SKIP_INTRO", "0") == "1", X, 180, W, v => Game.Settings().Set("PS3_SKIP_INTRO", v ? "1" : "0"));
            But(T._("shortcut"), X, 214, W, 32, false, () => { Game.Shortcut(); lNote.Text = T._("shortok"); }); But(T._("saves"), X, 251, H2, 32, false, () => { Directory.CreateDirectory(Game.SaveDir); Process.Start("explorer.exe", "\"" + Game.SaveDir + "\""); });
            But(T._("import"), X2, 251, H2, 32, false, () => { using (var d = new FolderBrowserDialog { Description = T._("importq"), ShowNewFolderButton = false }) if (d.ShowDialog(this) == DialogResult.OK) { int n = Game.Import(d.SelectedPath); lNote.Text = n > 0 ? T._("importok") + n : T._("importno"); } });
            But(T._("redo"), X, 288, W, 32, false, () => { game_ = Game.Disc() ?? ""; Show_("install"); }); lNote = Lab("", X, 326, W, 38, false); lNote.ForeColor = Color.FromArgb(130, 214, 255); Lab(T._("tip"), X, 366, W, 66, true); Tick(null, null);
        }
        body.ResumeLayout(); Invalidate(true);
    }
    void Go() {
        if (game_ == "") throw new Exception(T._("e_pick")); if (dest.Any(c => c > 126)) throw new Exception(T._("e_ascii")); if (game_.Any(c => c > 126)) copy = true;
        try { Directory.CreateDirectory(dest); string t = Path.Combine(dest, ".t" + Guid.NewGuid().ToString("N")); File.WriteAllText(t, ""); File.Delete(t); } catch { throw new Exception(T._("e_write") + "\n" + dest); }
        Show_("run"); t0 = DateTime.Now; ins = new Installer(); ins.Pct = v => BeginInvoke(new Action(() => { if (bar != null) bar.Value = v; })); ins.Step = s => BeginInvoke(new Action(() => { if (page == "run") { lStep.Tag = s; lStep.Text = T._(s); } }));
        string d = dest, gm = game_, pu = pup; bool cp = copy; new Thread(() => { bool ok = ins.Run(d, gm, pu, cp); if (!IsDisposed && IsHandleCreated) try { BeginInvoke(new Action(() => End(ok))); } catch { } }) { IsBackground = true }.Start();
    }
    void End(bool ok) {
        if (ok) { Logo(); Game.FirstSettings(); Game.Cfg().Set("ui", T.Codes[T.L]); Game.Cfg().Set("start", direct ? "game" : "launcher"); if (shortc) try { Game.Shortcut(); } catch { } Show_("main"); lNote.Text = T._("done"); return; }
        page = "install"; string m = ins.Stop ? T._("cancelled") : T._("e_" + ins.Err) + (ins.Detail != "" ? "\n" + ins.Detail : "") + "\n\n" + T._("log") + Path.Combine(Game.App, @"work\logs\install.log"); Show_("install"); MessageBox.Show(this, m, Text, MessageBoxButtons.OK, ins.Stop ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
    }
    void Tick(object a, EventArgs b) {
        if (page == "run" && lTime != null) lTime.Text = T._("elapsed") + (DateTime.Now - t0).ToString(@"h\:mm\:ss");
        if (game != null && game.HasExited) { int c = game.ExitCode; game = null; WindowState = FormWindowState.Normal; Activate(); if (Game.Crashed(c, glogs)) MessageBox.Show(this, T._("crash") + "\n" + glogs, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning); }
        if (page == "main" && bPlay != null) { bPlay.Enabled = game == null; bPlay.Text = T._(game == null ? "play" : "playing"); }
    }
    void Play() { if (Game.Running()) { lNote.Text = T._("playing"); return; } game = Game.Start(out glogs); WindowState = FormWindowState.Minimized; Tick(null, null); }
    public void Shot(string f) { ShowInTaskbar = false; StartPosition = FormStartPosition.Manual; Location = new Point(-4000, -4000); if (page == "run") { bar.Value = 46; lTime.Text = T._("elapsed") + "0:07:12"; lStep.Text = T._("s_build"); } Show(); Application.DoEvents(); using (var b = new Bitmap(Width, Height)) { DrawToBitmap(b, new Rectangle(0, 0, Width, Height)); b.Save(f); } }
    public void Page(string p) { Show_(p); }
}

static class P {
    [DllImport("user32")] static extern bool SetProcessDPIAware(); [DllImport("user32")] static extern short GetAsyncKeyState(int k);
    [STAThread] static int Main(string[] a) {
        SetProcessDPIAware(); Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false); bool setup = Installer.IsSetup; T.Set(Game.Cfg().Get("ui", T.Host()));
        Func<string, string> arg = n => { int i = Array.IndexOf(a, n); return i >= 0 && i + 1 < a.Length ? a[i + 1] : ""; };
        if (a.Contains("--shot")) { int i = Array.IndexOf(a, "--shot"); T.Set(a[i + 3]); using (var f = new F(true)) { f.Page(a[i + 2]); f.Shot(a[i + 1]); f.Page("x"); } return 0; }
        if (a.Contains("--auto")) { var ins = new Installer(); string d = arg("--dest") != "" ? arg("--dest") : Game.Root, last = ""; Directory.CreateDirectory(d); string lg = Path.Combine(d, "auto.log"); ins.Step = s => File.AppendAllText(lg, DateTime.Now.ToString("HH:mm:ss ") + s + "\r\n"); ins.Pct = v => last = v.ToString();
            bool ok = ins.Run(d, arg("--game"), arg("--pup"), a.Contains("--copy")); if (ok) { Game.FirstSettings(); Game.Cfg().Set("ui", T.Codes[T.L]); } File.AppendAllText(lg, DateTime.Now.ToString("HH:mm:ss ") + (ok ? "OK" : "ERRO " + ins.Err + " " + ins.Detail + " " + last) + "\r\n"); return ok ? 0 : 1; }
        if (a.Contains("--icon")) { Game.MakeIcon(); return 0; }
        if (a.Contains("--shortcut")) { Game.Shortcut(); return 0; }
        bool shift = (GetAsyncKeyState(0x10) & 0x8000) != 0;
        if (!setup && Game.Installed && !a.Contains("--launcher") && !shift && (a.Contains("--play") || Game.Cfg().Get("start", "launcher") == "game")) {
            if (Game.Running()) return 0; string logs = ""; try { Process p = Game.Start(out logs); p.WaitForExit(); if (Game.Crashed(p.ExitCode, logs)) MessageBox.Show(T._("crash") + "\n" + logs, "inFamous 1", MessageBoxButtons.OK, MessageBoxIcon.Warning); return p.ExitCode; } catch (Exception e) { MessageBox.Show(e.Message, "inFamous 1", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
        }
        Application.Run(new F(setup || !Game.Installed)); return 0;
    }
}

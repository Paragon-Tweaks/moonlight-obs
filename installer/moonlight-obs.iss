; Moonlight OBS - Unified Gaming PC & Streaming PC Inno Setup 6 Installer
; Copyright (c) 2026 Tulantro LLC (Paragon Tweaks) - @TheTulantro @ParagonTweaks
; Licensed under GPL-3.0-or-later

#define MyAppName "Moonlight OBS"
#define MyAppPublisher "Paragon Tweaks"
#define MyAppURL "https://paragontweaks.net"
#define MyAppRepoURL "https://github.com/Paragon-Tweaks/moonlight-obs"
#define MyAppSupportURL "https://github.com/Paragon-Tweaks/moonlight-obs/issues"
#define MyAppUpdatesURL "https://github.com/Paragon-Tweaks/moonlight-obs/releases"
; Pinned, verified official Sunshine release (Inno Setup verifies this SHA-256 and aborts the install on mismatch)
#define SunshineVersion "v2026.914.233613"
#define SunshineMsiUrl "https://github.com/SunshineStream/Sunshine/releases/download/v2026.914.233613/Sunshine-Windows-AMD64-installer.msi"
#define SunshineMsiSha256 "1d7fed8beecd5889dc7ff14cf9f42d6d38f37c3066c13c6c2a5f4e91847e0ccf"
#define SunshineReleasesUrl "https://github.com/SunshineStream/Sunshine/releases"

#ifndef MyAppVersion
  #define MyAppVersion "0.3.2"
#endif

#ifndef StageDir
  #define StageDir "..\dist\stage"
#endif

#ifndef OutputDirectory
  #define OutputDirectory "..\dist"
#endif

[Setup]
AppId={{B4E2D9A1-7C3F-4E8B-A192-6D4F8E3C9A10}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppSupportURL}
AppUpdatesURL={#MyAppUpdatesURL}
AppCopyright=Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
; Store uninstaller & shared metadata under Program Files so Gaming-only installs never touch OBS's ProgramData folder
DefaultDirName={autopf}\Moonlight OBS
DefaultGroupName=Moonlight OBS
DisableDirPage=yes
DisableProgramGroupPage=yes
UsePreviousAppDir=no
LicenseFile=..\LICENSE
OutputDir={#OutputDirectory}
OutputBaseFilename=MoonlightOBS-Setup-{#MyAppVersion}
SetupIconFile=..\assets\app.ico
UninstallDisplayIcon={app}\moonlight-obs.ico
UninstallDisplayName={#MyAppName} (OBS Plugin & Gaming PC Sender)
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
MinVersion=10.0.17763
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppName} - Dual-PC Setup (Gaming PC Sender & OBS Studio Plugin)
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}
CloseApplications=no
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "turkish"; MessagesFile: "compiler:Languages\Turkish.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"

[CustomMessages]
english.RolePageTitle=Choose This PC's Role
english.RolePageSub=Which PC is this?
english.RolePageDesc=Run this same installer on both PCs and choose the matching role for each one:
english.RoleStreaming=Streaming PC (the PC that runs OBS Studio)
english.RoleGaming=Gaming PC (the PC you play on; installs Sunshine and Moonlight OBS Sender)
english.RoleBoth=Install both roles on this PC (Gaming PC + Streaming PC, for testing)
english.TaskFirewall=Configure Windows Firewall rules for low-latency LAN streaming (private LAN ranges, all network profiles)
english.TaskDesktopIcon=Create a Desktop shortcut for Moonlight OBS Sender (Gaming PC)
english.LaunchSender=Launch Moonlight OBS Sender now
english.ObsLocPageTitle=OBS Studio Install Location
english.ObsLocPageSub=Where is OBS Studio installed on this PC?
english.ObsLocPageDesc=Choose Standard OBS Studio for normal installs, or Portable OBS Studio if you launch OBS with --portable or portable_mode.txt:
english.ObsLocStandard=Standard OBS Studio (Recommended - C:\ProgramData\obs-studio\plugins)
english.ObsLocPortable=Portable OBS Studio folder (--portable)
english.ObsLocFolderLabel=Portable OBS Studio root folder (containing bin, data, and obs-plugins):
english.ObsLocBrowse=Browse...

german.RolePageTitle=Rolle dieses PCs waehlen
german.RolePageSub=Welcher PC ist dies?
german.RolePageDesc=Fuehre diesen Installer auf beiden PCs aus und waehle jeweils die passende Rolle:
german.RoleStreaming=Streaming-PC (der PC mit OBS Studio)
german.RoleGaming=Gaming-PC (der PC zum Spielen; installiert Sunshine und Moonlight OBS Sender)
german.RoleBoth=Beide Rollen auf diesem PC installieren (Gaming-PC + Streaming-PC, zum Testen)
german.TaskFirewall=Windows-Firewall-Regeln fuer LAN-Streaming mit niedriger Latenz konfigurieren
german.TaskDesktopIcon=Desktop-Verknuepfung fuer Moonlight OBS Sender erstellen (Gaming-PC)
german.LaunchSender=Moonlight OBS Sender jetzt starten
german.ObsLocPageTitle=OBS Studio Installationsort
german.ObsLocPageSub=Wo ist OBS Studio auf diesem PC installiert?
german.ObsLocPageDesc=Waehle Standard OBS Studio fuer normale Installationen oder Portables OBS Studio fuer --portable:
german.ObsLocStandard=Standard OBS Studio (Empfohlen - C:\ProgramData\obs-studio\plugins)
german.ObsLocPortable=Portabler OBS Studio Ordner (--portable)
german.ObsLocFolderLabel=Portabler OBS Studio Hauptordner (mit bin, data und obs-plugins):
german.ObsLocBrowse=Durchsuchen...

spanish.RolePageTitle=Elegir el rol de este PC
spanish.RolePageSub=Que PC es este?
spanish.RolePageDesc=Ejecuta este mismo instalador en ambos PCs y elige el rol correspondiente en cada uno:
spanish.RoleStreaming=PC de streaming (el PC que ejecuta OBS Studio)
spanish.RoleGaming=PC de juegos (el PC donde juegas; instala Sunshine y Moonlight OBS Sender)
spanish.RoleBoth=Instalar ambos roles en este PC (PC de juegos + PC de streaming, para pruebas)
spanish.TaskFirewall=Configurar reglas de Firewall de Windows para streaming LAN de baja latencia
spanish.TaskDesktopIcon=Crear acceso directo en el escritorio para Moonlight OBS Sender (PC de juegos)
spanish.LaunchSender=Abrir Moonlight OBS Sender ahora
spanish.ObsLocPageTitle=Ubicacion de OBS Studio
spanish.ObsLocPageSub=Donde esta instalado OBS Studio en este PC?
spanish.ObsLocPageDesc=Elige OBS Studio estandar para instalaciones normales, o carpeta portable de OBS Studio para --portable:
spanish.ObsLocStandard=OBS Studio estandar (Recomendado - C:\ProgramData\obs-studio\plugins)
spanish.ObsLocPortable=Carpeta portable de OBS Studio (--portable)
spanish.ObsLocFolderLabel=Carpeta raiz de OBS Studio portable (contiene bin, data y obs-plugins):
spanish.ObsLocBrowse=Examinar...

french.RolePageTitle=Choisir le role de ce PC
french.RolePageSub=Quel est ce PC?
french.RolePageDesc=Executez ce meme installateur sur les deux PC et choisissez le role adapte pour chacun:
french.RoleStreaming=PC de streaming (le PC qui execute OBS Studio)
french.RoleGaming=PC de jeu (le PC sur lequel vous jouez; installe Sunshine et Moonlight OBS Sender)
french.RoleBoth=Installer les deux roles sur ce PC (PC de jeu + PC de streaming, pour les tests)
french.TaskFirewall=Configurer les regles du Pare-feu Windows pour le streaming LAN faible latence
french.TaskDesktopIcon=Creer un raccourci Bureau pour Moonlight OBS Sender (PC de jeu)
french.LaunchSender=Lancer Moonlight OBS Sender maintenant
french.ObsLocPageTitle=Emplacement d'OBS Studio
french.ObsLocPageSub=Ou est installe OBS Studio sur ce PC?
french.ObsLocPageDesc=Choisissez OBS Studio standard pour une installation normale, ou dossier portable OBS Studio pour --portable:
french.ObsLocStandard=OBS Studio standard (Recommande - C:\ProgramData\obs-studio\plugins)
french.ObsLocPortable=Dossier portable OBS Studio (--portable)
french.ObsLocFolderLabel=Dossier racine d'OBS Studio portable (contenant bin, data et obs-plugins):
french.ObsLocBrowse=Parcourir...

italian.RolePageTitle=Scegli il ruolo di questo PC
italian.RolePageSub=Quale PC e questo?
italian.RolePageDesc=Esegui questo stesso programma di installazione su entrambi i PC e scegli il ruolo corretto:
italian.RoleStreaming=PC da streaming (il PC che esegue OBS Studio)
italian.RoleGaming=PC da gioco (il PC su cui giochi; installa Sunshine e Moonlight OBS Sender)
italian.RoleBoth=Installa entrambi i ruoli su questo PC (PC da gioco + PC da streaming, per test)
italian.TaskFirewall=Configura regole Windows Firewall per streaming LAN a bassa latenza
italian.TaskDesktopIcon=Crea collegamento sul desktop per Moonlight OBS Sender (PC da gioco)
italian.LaunchSender=Avvia Moonlight OBS Sender ora
italian.ObsLocPageTitle=Percorso di OBS Studio
italian.ObsLocPageSub=Dove e installato OBS Studio su questo PC?
italian.ObsLocPageDesc=Scegli OBS Studio standard per installazioni normali, oppure cartella portatile di OBS Studio per --portable:
italian.ObsLocStandard=OBS Studio standard (Consigliato - C:\ProgramData\obs-studio\plugins)
italian.ObsLocPortable=Cartella portatile di OBS Studio (--portable)
italian.ObsLocFolderLabel=Cartella principale di OBS Studio portatile (con bin, data e obs-plugins):
italian.ObsLocBrowse=Sfoglia...

brazilianportuguese.RolePageTitle=Escolha a funcao deste PC
brazilianportuguese.RolePageSub=Qual PC e este?
brazilianportuguese.RolePageDesc=Execute este mesmo instalador nos dois PCs e escolha a funcao correspondente em cada um:
brazilianportuguese.RoleStreaming=PC de streaming (o PC que executa o OBS Studio)
brazilianportuguese.RoleGaming=PC Gamer (o PC em que voce joga; instala Sunshine e Moonlight OBS Sender)
brazilianportuguese.RoleBoth=Instalar ambas as funcoes neste PC (PC Gamer + PC de streaming, para testes)
brazilianportuguese.TaskFirewall=Configurar regras do Firewall do Windows para streaming LAN de baixa latencia
brazilianportuguese.TaskDesktopIcon=Criar atalho na Area de Trabalho para Moonlight OBS Sender (PC Gamer)
brazilianportuguese.LaunchSender=Abrir Moonlight OBS Sender agora
brazilianportuguese.ObsLocPageTitle=Local de instalacao do OBS Studio
brazilianportuguese.ObsLocPageSub=Onde o OBS Studio esta instalado neste PC?
brazilianportuguese.ObsLocPageDesc=Escolha OBS Studio padrao para instalacoes normais, ou pasta portatil do OBS Studio para --portable:
brazilianportuguese.ObsLocStandard=OBS Studio padrao (Recomendado - C:\ProgramData\obs-studio\plugins)
brazilianportuguese.ObsLocPortable=Pasta portatil do OBS Studio (--portable)
brazilianportuguese.ObsLocFolderLabel=Pasta raiz do OBS Studio portatil (com bin, data e obs-plugins):
brazilianportuguese.ObsLocBrowse=Procurar...

polish.RolePageTitle=Wybierz role tego komputera
polish.RolePageSub=Ktory to komputer?
polish.RolePageDesc=Uruchom ten sam instalator na obu komputerach i wybierz odpowiednia role dla kazdego z nich:
polish.RoleStreaming=Komputer do streamingu (komputer z OBS Studio)
polish.RoleGaming=Komputer do gier (komputer na ktorym grasz; instaluje Sunshine i Moonlight OBS Sender)
polish.RoleBoth=Zainstaluj obie role na tym komputerze (do gier + do streamingu, do testow)
polish.TaskFirewall=Skonfiguruj reguly Zapory Windows dla streamingu LAN o niskim opoznieniu
polish.TaskDesktopIcon=Utworz skrot na pulpicie dla Moonlight OBS Sender (Komputer do gier)
polish.LaunchSender=Uruchom Moonlight OBS Sender teraz
polish.ObsLocPageTitle=Lokalizacja OBS Studio
polish.ObsLocPageSub=Gdzie zainstalowano OBS Studio na tym komputerze?
polish.ObsLocPageDesc=Wybierz standardowy OBS Studio dla zwyklych instalacji albo przenosny folder OBS Studio dla --portable:
polish.ObsLocStandard=Standardowy OBS Studio (Zalecane - C:\ProgramData\obs-studio\plugins)
polish.ObsLocPortable=Przenosny folder OBS Studio (--portable)
polish.ObsLocFolderLabel=Folder glowny przenosnego OBS Studio (zawierajacy bin, data i obs-plugins):
polish.ObsLocBrowse=Przegladaj...

russian.RolePageTitle=Выберите роль этого ПК
russian.RolePageSub=Какой это ПК?
russian.RolePageDesc=Запустите этот установщик на обоих ПК и выберите нужную роль для каждого:
russian.RoleStreaming=Стрим-ПК (ПК с установленным OBS Studio)
russian.RoleGaming=Игровой ПК (ПК для игр; устанавливает Sunshine и Moonlight OBS Sender)
russian.RoleBoth=Установить обе роли на этом ПК (Игровой + Стрим-ПК, для тестирования)
russian.TaskFirewall=Настроить правила брандмауэра Windows для LAN-стриминга с низкой задержкой
russian.TaskDesktopIcon=Создать ярлык на рабочем столе для Moonlight OBS Sender (Игровой ПК)
russian.LaunchSender=Запустить Moonlight OBS Sender сейчас
russian.ObsLocPageTitle=Расположение OBS Studio
russian.ObsLocPageSub=Где установлен OBS Studio на этом ПК?
russian.ObsLocPageDesc=Выберите стандартный OBS Studio для обычной установки или портативную папку OBS Studio для --portable:
russian.ObsLocStandard=Стандартный OBS Studio (Рекомендуется - C:\ProgramData\obs-studio\plugins)
russian.ObsLocPortable=Портативная папка OBS Studio (--portable)
russian.ObsLocFolderLabel=Корневая папка портативного OBS Studio (содержит bin, data и obs-plugins):
russian.ObsLocBrowse=Обзор...

ukrainian.RolePageTitle=Виберіть роль цього ПК
ukrainian.RolePageSub=Який це ПК?
ukrainian.RolePageDesc=Запустіть цей інсталятор на обох ПК і виберіть відповідну роль для кожного:
ukrainian.RoleStreaming=Стрім-ПК (ПК, на якому працює OBS Studio)
ukrainian.RoleGaming=Ігровий ПК (ПК для ігор; встановлює Sunshine та Moonlight OBS Sender)
ukrainian.RoleBoth=Встановити обидві ролі на цьому ПК (Ігровий + Стрім-ПК, для тестування)
ukrainian.TaskFirewall=Налаштувати правила брандмауера Windows для LAN-стрімінгу з низькою затримкою
ukrainian.TaskDesktopIcon=Створити ярлик на робочому столі для Moonlight OBS Sender (Ігровий ПК)
ukrainian.LaunchSender=Запустити Moonlight OBS Sender зараз
ukrainian.ObsLocPageTitle=Розташування OBS Studio
ukrainian.ObsLocPageSub=Де встановлено OBS Studio на цьому ПК?
ukrainian.ObsLocPageDesc=Виберіть стандартний OBS Studio для звичайного встановлення або портативну папку OBS Studio для --portable:
ukrainian.ObsLocStandard=Стандартний OBS Studio (Рекомендовано - C:\ProgramData\obs-studio\plugins)
ukrainian.ObsLocPortable=Портативна папка OBS Studio (--portable)
ukrainian.ObsLocFolderLabel=Коренева папка портативного OBS Studio (містить bin, data та obs-plugins):
ukrainian.ObsLocBrowse=Огляд...

turkish.RolePageTitle=Bu Bilgisayarin Rolunu Secin
turkish.RolePageSub=Bu hangi bilgisayar?
turkish.RolePageDesc=Ayni kurulumu her iki bilgisayarda da calistirin ve her biri icin uygun rolu secin:
turkish.RoleStreaming=Yayin PC (OBS Studio calistiran bilgisayar)
turkish.RoleGaming=Oyun PC (Oyun oynadiginiz bilgisayar; Sunshine ve Moonlight OBS Sender kurar)
turkish.RoleBoth=Bu bilgisayara her iki rolu de kur (Oyun PC + Yayin PC, test icin)
turkish.TaskFirewall=Dusuk gecikmeli LAN yayini icin Windows Guvenlik Duvari kurallarini ayarla
turkish.TaskDesktopIcon=Moonlight OBS Sender icin masaustu kisayolu olustur (Oyun PC)
turkish.LaunchSender=Moonlight OBS Sender uygulamasini simdi baslat
turkish.ObsLocPageTitle=OBS Studio Kurulum Konumu
turkish.ObsLocPageSub=OBS Studio bu bilgisayarda nerede kurulu?
turkish.ObsLocPageDesc=Normal kurulumlar icin Standart OBS Studio veya --portable icin Tasinabilir OBS Studio klasorunu secin:
turkish.ObsLocStandard=Standart OBS Studio (Onerilen - C:\ProgramData\obs-studio\plugins)
turkish.ObsLocPortable=Tasinabilir OBS Studio klasoru (--portable)
turkish.ObsLocFolderLabel=Tasinabilir OBS Studio kok klasoru (bin, data ve obs-plugins iceren):
turkish.ObsLocBrowse=Gozat...

japanese.RolePageTitle=このPCの役割を選択
japanese.RolePageSub=このPCはどちらですか？
japanese.RolePageDesc=両方のPCでこのインストーラーを実行し、それぞれに合った役割を選択してください:
japanese.RoleStreaming=配信PC (OBS Studioを実行するPC)
japanese.RoleGaming=ゲーミングPC (ゲームをプレイするPC。SunshineとMoonlight OBS Senderを導入)
japanese.RoleBoth=このPCに両方の役割をインストール (ゲーミングPC + 配信PC、テスト用)
japanese.TaskFirewall=低遅延LAN配信用のWindowsファイアウォール規則を設定する
japanese.TaskDesktopIcon=Moonlight OBS Senderのデスクトップショートカットを作成 (ゲーミングPC)
japanese.LaunchSender=今すぐMoonlight OBS Senderを起動
japanese.ObsLocPageTitle=OBS Studioのインストール先
japanese.ObsLocPageSub=このPCのOBS Studioはどこにありますか？
japanese.ObsLocPageDesc=通常版は標準OBS Studioを、--portable版はポータブルOBS Studioフォルダーを選択してください:
japanese.ObsLocStandard=標準OBS Studio (推奨 - C:\ProgramData\obs-studio\plugins)
japanese.ObsLocPortable=ポータブルOBS Studioフォルダー (--portable)
japanese.ObsLocFolderLabel=ポータブルOBS Studioのルートフォルダー (bin, data, obs-pluginsがある場所):
japanese.ObsLocBrowse=参照...

korean.RolePageTitle=이 PC의 역할 선택
korean.RolePageSub=어떤 PC인가요?
korean.RolePageDesc=두 PC 모두에서 이 설치 프로그램을 실행하고 각각에 맞는 역할을 선택하세요:
korean.RoleStreaming=송출 PC (OBS Studio를 실행하는 PC)
korean.RoleGaming=게이밍 PC (게임을 플레이하는 PC, Sunshine 및 Moonlight OBS Sender 설치)
korean.RoleBoth=이 PC에 두 역할 모두 설치 (게이밍 PC + 송출 PC, 테스트용)
korean.TaskFirewall=저지연 LAN 스트리밍용 Windows 방화벽 규칙 구성
korean.TaskDesktopIcon=Moonlight OBS Sender 바탕 화면 바로 가기 만들기 (게이밍 PC)
korean.LaunchSender=지금 Moonlight OBS Sender 실행
korean.ObsLocPageTitle=OBS Studio 설치 위치
korean.ObsLocPageSub=이 PC에 OBS Studio가 어디에 설치되어 있나요?
korean.ObsLocPageDesc=일반 설치는 표준 OBS Studio를, --portable 실행 시에는 포터블 OBS Studio 폴더를 선택하세요:
korean.ObsLocStandard=표준 OBS Studio (권장 - C:\ProgramData\obs-studio\plugins)
korean.ObsLocPortable=포터블 OBS Studio 폴더 (--portable)
korean.ObsLocFolderLabel=포터블 OBS Studio 루트 폴더 (bin, data, obs-plugins가 있는 폴더):
korean.ObsLocBrowse=찾아보기...

[Tasks]
Name: "firewall"; Description: "{cm:TaskFirewall}"; GroupDescription: "Networking (Recommended):"
Name: "desktopicon"; Description: "{cm:TaskDesktopIcon}"; GroupDescription: "Shortcuts:"; Check: IsGamingRole

[Files]
; Icon for Add/Remove Programs inside {app}
Source: "..\assets\app.ico"; DestDir: "{app}"; DestName: "moonlight-obs.ico"; Flags: ignoreversion

; Streaming PC - Standard OBS Studio (Universal OBS 31.1 / 32 / 33 plugin + FFmpeg 7/8 backends + 14 locales)
Source: "{#StageDir}\bin\64bit\moonlight-obs.dll"; DestDir: "{commonappdata}\obs-studio\plugins\moonlight-obs\bin\64bit"; Flags: ignoreversion; Check: IsStandardStreamingRole
Source: "{#StageDir}\bin\64bit\moonlight-dec-ff7.dll"; DestDir: "{commonappdata}\obs-studio\plugins\moonlight-obs\bin\64bit"; Flags: ignoreversion; Check: IsStandardStreamingRole
Source: "{#StageDir}\bin\64bit\moonlight-dec-ff8.dll"; DestDir: "{commonappdata}\obs-studio\plugins\moonlight-obs\bin\64bit"; Flags: ignoreversion; Check: IsStandardStreamingRole
Source: "{#StageDir}\data\locale\*.ini"; DestDir: "{commonappdata}\obs-studio\plugins\moonlight-obs\data\locale"; Flags: ignoreversion; Check: IsStandardStreamingRole

; Streaming PC - Portable OBS Studio (--portable / portable_mode.txt ignores ProgramData by design)
Source: "{#StageDir}\bin\64bit\moonlight-obs.dll"; DestDir: "{code:GetPortableObsBinDir}"; Flags: ignoreversion; Check: IsPortableStreamingRole
Source: "{#StageDir}\bin\64bit\moonlight-dec-ff7.dll"; DestDir: "{code:GetPortableObsBinDir}"; Flags: ignoreversion; Check: IsPortableStreamingRole
Source: "{#StageDir}\bin\64bit\moonlight-dec-ff8.dll"; DestDir: "{code:GetPortableObsBinDir}"; Flags: ignoreversion; Check: IsPortableStreamingRole
Source: "{#StageDir}\data\locale\*.ini"; DestDir: "{code:GetPortableObsLocaleDir}"; Flags: ignoreversion; Check: IsPortableStreamingRole

; Gaming PC (Native dark pairing & Sunshine companion app)
Source: "{#StageDir}\sender\MoonlightOBS-Sender.exe"; DestDir: "{autopf}\Moonlight OBS Sender"; Flags: ignoreversion; Check: IsGamingRole

[Icons]
Name: "{autoprograms}\Moonlight OBS Sender"; Filename: "{autopf}\Moonlight OBS Sender\MoonlightOBS-Sender.exe"; Check: IsGamingRole
Name: "{autodesktop}\Moonlight OBS Sender"; Filename: "{autopf}\Moonlight OBS Sender\MoonlightOBS-Sender.exe"; Tasks: desktopicon; Check: IsGamingRole

[Run]
; Streaming PC: no inbound rule is needed (OBS initiates every connection outbound; Windows' built-in mDNS rules
; handle discovery). Remove inbound rules created by older Moonlight OBS versions.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (LAN & Stream)"""; Flags: runhidden; Check: IsStreamingRole
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (Streaming PC)"""; Flags: runhidden; Check: IsStreamingRole

; Gaming PC: silently install official Sunshine MSI if downloaded
Filename: "{sys}\msiexec.exe"; Parameters: "/i ""{tmp}\Sunshine-Installer.msi"" /qn /norestart"; StatusMsg: "Installing Sunshine Host Service (official Sunshine {#SunshineVersion} installer)..."; Flags: runhidden waituntilterminated; Check: ShouldInstallSunshineMsi

; Gaming PC: apply optimal dual-PC defaults, set fresh local pairing credentials, and start SunshineService
Filename: "{autopf}\Moonlight OBS Sender\MoonlightOBS-Sender.exe"; Parameters: "--setup-sunshine"; StatusMsg: "Tuning Sunshine for dual-PC low-latency streaming..."; Flags: runhidden waituntilterminated; Check: IsGamingRole

; Gaming PC Windows Firewall rules (TCP pairing/HTTPS/RTSP + UDP stream), scoped to Sunshine's own executable and
; to private LAN + link-local source ranges. profile=any keeps "Public" Ethernet adapters and cross-subnet / VLAN
; home setups working, while the remoteip scope blocks public internet sources and the program scope blocks
; unrelated processes.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (Gaming PC TCP)"""; Flags: runhidden; Check: IsGamingRole
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Moonlight OBS (Gaming PC TCP)"" dir=in action=allow protocol=TCP localport=47984,47989,48010 program=""{autopf}\Sunshine\sunshine.exe"" remoteip=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,169.254.0.0/16 profile=any"; Flags: runhidden; Tasks: firewall; Check: IsGamingRole
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (Gaming PC UDP)"""; Flags: runhidden; Check: IsGamingRole
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Moonlight OBS (Gaming PC UDP)"" dir=in action=allow protocol=UDP localport=47998-48010 program=""{autopf}\Sunshine\sunshine.exe"" remoteip=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,169.254.0.0/16 profile=any"; Flags: runhidden; Tasks: firewall; Check: IsGamingRole

; Launch Moonlight OBS Sender on finish for Gaming PC
Filename: "{autopf}\Moonlight OBS Sender\MoonlightOBS-Sender.exe"; Description: "{cm:LaunchSender}"; Flags: nowait postinstall skipifsilent; Check: IsGamingRole

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (LAN & Stream)"""; Flags: runhidden; RunOnceId: "RemoveOldFirewall"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (Streaming PC)"""; Flags: runhidden; RunOnceId: "RemoveStreamingFirewall"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (Gaming PC TCP)"""; Flags: runhidden; RunOnceId: "RemoveGamingTcpFirewall"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (Gaming PC UDP)"""; Flags: runhidden; RunOnceId: "RemoveGamingUdpFirewall"
Filename: "{sys}\reg.exe"; Parameters: "delete ""HKCU\Software\Microsoft\Windows\CurrentVersion\Run"" /v MoonlightOBSAutoTune /f"; Flags: runhidden; RunOnceId: "RemoveAutoTuneStartup"
Filename: "{sys}\reg.exe"; Parameters: "delete ""HKLM\Software\Microsoft\Windows\CurrentVersion\Run"" /v MoonlightOBSAutoTune /f"; Flags: runhidden; RunOnceId: "RemoveMachineAutoTuneStartup"
; Safely clean up ProgramData\MoonlightOBS via the hardened Sender helper (refuses junctions/untrusted owners)
Filename: "{autopf}\Moonlight OBS Sender\MoonlightOBS-Sender.exe"; Parameters: "--uninstall-cleanup"; Flags: runhidden waituntilterminated skipifdoesntexist; RunOnceId: "RemoveProgramDataSenderState"

[UninstallDelete]
Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\moonlight-obs\bin\64bit"
Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\moonlight-obs\bin"
Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\moonlight-obs\data\locale"
Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\moonlight-obs\data"
Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\moonlight-obs"
Type: dirifempty; Name: "{autopf}\Moonlight OBS Sender"
Type: dirifempty; Name: "{app}"

[Code]
var
  RolePage: TInputOptionWizardPage;
  BothDivider: TBevel;
  BothCheckBox: TNewCheckBox;
  ObsLocPage: TInputOptionWizardPage;
  PortableDirLabel: TNewStaticText;
  PortableDirEdit: TNewEdit;
  PortableBrowseBtn: TNewButton;
  DownloadPage: TDownloadWizardPage;
  SunshineMsiDownloaded: Boolean;

function IsObsInstalled(): Boolean;
begin
  Result :=
    FileExists(ExpandConstant('{autopf}\obs-studio\bin\64bit\obs64.exe')) or
    FileExists(ExpandConstant('{pf32}\obs-studio\bin\64bit\obs64.exe'));
end;

function IsSunshineInstalled(): Boolean;
begin
  Result :=
    FileExists(ExpandConstant('{autopf}\Sunshine\sunshine.exe')) or
    FileExists(ExpandConstant('{pf32}\Sunshine\sunshine.exe'));
end;

function IsBothSelected(): Boolean;
begin
  Result := (BothCheckBox <> nil) and BothCheckBox.Checked;
end;

function IsStreamingRole(): Boolean;
begin
  if IsBothSelected() then
    Result := True
  else if RolePage = nil then
    Result := True
  else
    Result := (RolePage.SelectedValueIndex = 0);
end;

function IsPortableObsSelected(): Boolean;
begin
  Result := (ObsLocPage <> nil) and (ObsLocPage.SelectedValueIndex = 1);
end;

function IsStandardStreamingRole(): Boolean;
begin
  Result := IsStreamingRole() and (not IsPortableObsSelected());
end;

function IsPortableStreamingRole(): Boolean;
begin
  Result := IsStreamingRole() and IsPortableObsSelected();
end;

function NormalizePortableObsDir(RawDir: String): String;
var
  Dir, LowerDir: String;
begin
  Dir := RemoveBackslashUnlessRoot(Trim(RawDir));
  LowerDir := Lowercase(Dir);
  // If the user selected <OBS_Root>\bin\64bit directly, step back up to <OBS_Root>
  if (Length(LowerDir) > 10) and
     (Copy(LowerDir, Length(LowerDir) - 9, 10) = '\bin\64bit') and
     FileExists(Dir + '\obs64.exe') then
  begin
    Dir := RemoveBackslashUnlessRoot(Copy(Dir, 1, Length(Dir) - 10));
  end;
  Result := Dir;
end;

function GetPortableObsBinDir(Param: String): String;
begin
  Result := NormalizePortableObsDir(PortableDirEdit.Text) + '\obs-plugins\64bit';
end;

function GetPortableObsLocaleDir(Param: String): String;
begin
  Result := NormalizePortableObsDir(PortableDirEdit.Text) + '\data\obs-plugins\moonlight-obs\locale';
end;

function IsGamingRole(): Boolean;
begin
  if IsBothSelected() then
    Result := True
  else if RolePage = nil then
    Result := False
  else
    Result := (RolePage.SelectedValueIndex = 1);
end;

procedure UpdateRoleControlsState();
begin
  if (RolePage <> nil) and (BothCheckBox <> nil) then
    RolePage.CheckListBox.Enabled := not BothCheckBox.Checked;
end;

procedure BothCheckBoxClick(Sender: TObject);
begin
  UpdateRoleControlsState();
end;

procedure UpdateObsLocControlsState();
var
  UsePortable: Boolean;
begin
  UsePortable := IsPortableObsSelected();
  if PortableDirLabel <> nil then
    PortableDirLabel.Enabled := UsePortable;
  if PortableDirEdit <> nil then
    PortableDirEdit.Enabled := UsePortable;
  if PortableBrowseBtn <> nil then
    PortableBrowseBtn.Enabled := UsePortable;
end;

procedure ObsLocOptionChanged(Sender: TObject);
begin
  UpdateObsLocControlsState();
end;

procedure PortableBrowseClick(Sender: TObject);
var
  Dir: String;
begin
  Dir := NormalizePortableObsDir(PortableDirEdit.Text);
  if BrowseForFolder(CustomMessage('ObsLocFolderLabel'), Dir, False) then
  begin
    PortableDirEdit.Text := NormalizePortableObsDir(Dir);
  end;
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (ObsLocPage <> nil) and (PageID = ObsLocPage.ID) and (not IsStreamingRole());
end;

function ShouldInstallSunshineMsi(): Boolean;
begin
  Result := IsGamingRole() and SunshineMsiDownloaded and FileExists(ExpandConstant('{tmp}\Sunshine-Installer.msi'));
end;

function IsProcessRunning(ExeName: String): Boolean;
var
  ResultCode: Integer;
begin
  Result := False;
  if Exec(ExpandConstant('{sys}\cmd.exe'),
          '/C tasklist /FI "IMAGENAME eq ' + ExeName + '" 2>NUL | find /I "' + ExeName + '" >NUL',
          '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
  begin
    Result := (ResultCode = 0);
  end;
end;

function EnsureAppClosed(ExeName: String; FriendlyName: String; ActionLabel: String; IsSilent: Boolean): Boolean;
var
  Choice: Integer;
begin
  Result := True;
  while IsProcessRunning(ExeName) do
  begin
    if IsSilent then
    begin
      Result := False;
      Exit;
    end;
    Choice := MsgBox(
      FriendlyName + ' (' + ExeName + ') is currently running.' + #13#10 + #13#10 +
      'Please close ' + FriendlyName + ' before ' + ActionLabel + ' Moonlight OBS so files can be updated cleanly.' + #13#10 + #13#10 +
      'Click Retry once closed, or Cancel to exit.',
      mbInformation, MB_RETRYCANCEL);
    if Choice = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  if IsBothSelected() then
    SetPreviousData(PreviousDataKey, 'PCRole', '2')
  else if RolePage <> nil then
    SetPreviousData(PreviousDataKey, 'PCRole', IntToStr(RolePage.SelectedValueIndex));

  if IsStreamingRole() then
  begin
    if IsPortableObsSelected() then
    begin
      SetPreviousData(PreviousDataKey, 'ObsPortableMode', '1');
      SetPreviousData(PreviousDataKey, 'ObsPortableDir', NormalizePortableObsDir(PortableDirEdit.Text));
    end else
    begin
      SetPreviousData(PreviousDataKey, 'ObsPortableMode', '0');
      SetPreviousData(PreviousDataKey, 'ObsPortableDir', '');
    end;
  end;
end;

procedure InitializeWizard();
var
  PrevRole: String;
  RoleParam: String;
  PrevIdx: Integer;
  PortableParam: String;
  PrevPortableMode: String;
  PrevPortableDir: String;
  BrowseW: Integer;
begin
  SunshineMsiDownloaded := False;

  RolePage := CreateInputOptionPage(
    wpLicense,
    CustomMessage('RolePageTitle'),
    CustomMessage('RolePageSub'),
    CustomMessage('RolePageDesc'),
    True,
    False);

  RolePage.Add(CustomMessage('RoleStreaming'));
  RolePage.Add(CustomMessage('RoleGaming'));

  BothDivider := TBevel.Create(RolePage);
  BothDivider.Parent := RolePage.Surface;
  BothDivider.Shape := bsTopLine;
  BothDivider.Left := 0;
  BothDivider.Top := RolePage.SurfaceHeight - ScaleY(42);
  BothDivider.Width := RolePage.SurfaceWidth;
  BothDivider.Height := ScaleY(2);

  BothCheckBox := TNewCheckBox.Create(RolePage);
  BothCheckBox.Parent := RolePage.Surface;
  BothCheckBox.Caption := CustomMessage('RoleBoth');
  BothCheckBox.Left := 0;
  BothCheckBox.Top := RolePage.SurfaceHeight - ScaleY(30);
  BothCheckBox.Width := RolePage.SurfaceWidth;
  BothCheckBox.Height := ScaleY(22);
  BothCheckBox.Checked := False;
  BothCheckBox.OnClick := @BothCheckBoxClick;

  // Default to Streaming PC unless a prior install saved another role or /ROLE= was passed
  RoleParam := Lowercase(Trim(ExpandConstant('{param:ROLE|}')));
  PrevRole := GetPreviousData('PCRole', '');
  PrevIdx := StrToIntDef(PrevRole, -1);

  if RoleParam = 'both' then
  begin
    RolePage.SelectedValueIndex := 0;
    BothCheckBox.Checked := True;
  end else if RoleParam = 'gaming' then
  begin
    RolePage.SelectedValueIndex := 1;
    BothCheckBox.Checked := False;
  end else if RoleParam = 'streaming' then
  begin
    RolePage.SelectedValueIndex := 0;
    BothCheckBox.Checked := False;
  end else if PrevIdx = 2 then
  begin
    RolePage.SelectedValueIndex := 0;
    BothCheckBox.Checked := True;
  end else if PrevIdx = 1 then
  begin
    RolePage.SelectedValueIndex := 1;
    BothCheckBox.Checked := False;
  end else
  begin
    RolePage.SelectedValueIndex := 0;
    BothCheckBox.Checked := False;
  end;
  UpdateRoleControlsState();

  // Streaming PC OBS Studio Install Location (Standard ProgramData vs Portable OBS root folder)
  ObsLocPage := CreateInputOptionPage(
    RolePage.ID,
    CustomMessage('ObsLocPageTitle'),
    CustomMessage('ObsLocPageSub'),
    CustomMessage('ObsLocPageDesc'),
    True,
    False);

  ObsLocPage.Add(CustomMessage('ObsLocStandard'));
  ObsLocPage.Add(CustomMessage('ObsLocPortable'));
  ObsLocPage.CheckListBox.Height := ScaleY(56);
  ObsLocPage.CheckListBox.OnClickCheck := @ObsLocOptionChanged;
  ObsLocPage.CheckListBox.OnClick := @ObsLocOptionChanged;

  PortableDirLabel := TNewStaticText.Create(ObsLocPage);
  PortableDirLabel.Parent := ObsLocPage.Surface;
  PortableDirLabel.Caption := CustomMessage('ObsLocFolderLabel');
  PortableDirLabel.Left := 0;
  PortableDirLabel.Top := ObsLocPage.CheckListBox.Top + ObsLocPage.CheckListBox.Height + ScaleY(14);
  PortableDirLabel.Width := ObsLocPage.SurfaceWidth;
  PortableDirLabel.AutoSize := True;

  BrowseW := ScaleX(84);
  PortableDirEdit := TNewEdit.Create(ObsLocPage);
  PortableDirEdit.Parent := ObsLocPage.Surface;
  PortableDirEdit.Left := 0;
  PortableDirEdit.Top := PortableDirLabel.Top + PortableDirLabel.Height + ScaleY(6);
  PortableDirEdit.Width := ObsLocPage.SurfaceWidth - BrowseW - ScaleX(8);

  PortableBrowseBtn := TNewButton.Create(ObsLocPage);
  PortableBrowseBtn.Parent := ObsLocPage.Surface;
  PortableBrowseBtn.Caption := CustomMessage('ObsLocBrowse');
  PortableBrowseBtn.Left := PortableDirEdit.Left + PortableDirEdit.Width + ScaleX(8);
  PortableBrowseBtn.Top := PortableDirEdit.Top - ScaleY(1);
  PortableBrowseBtn.Width := BrowseW;
  PortableBrowseBtn.Height := PortableDirEdit.Height + ScaleY(2);
  PortableBrowseBtn.OnClick := @PortableBrowseClick;

  PortableParam := NormalizePortableObsDir(ExpandConstant('{param:PORTABLEOBS|}'));
  PrevPortableMode := GetPreviousData('ObsPortableMode', '0');
  PrevPortableDir := NormalizePortableObsDir(GetPreviousData('ObsPortableDir', ''));

  if PortableParam <> '' then
  begin
    ObsLocPage.SelectedValueIndex := 1;
    PortableDirEdit.Text := PortableParam;
  end else if (PrevPortableMode = '1') and (PrevPortableDir <> '') then
  begin
    ObsLocPage.SelectedValueIndex := 1;
    PortableDirEdit.Text := PrevPortableDir;
  end else
  begin
    ObsLocPage.SelectedValueIndex := 0;
    PortableDirEdit.Text := PrevPortableDir;
  end;
  UpdateObsLocControlsState();

  DownloadPage := CreateDownloadPage(
    'Downloading Sunshine Host Service',
    'Fetching the official Sunshine {#SunshineVersion} installer from GitHub for your Gaming PC (SHA-256 verified)...',
    nil);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  PortableDir: String;
begin
  Result := True;

  if CurPageID = RolePage.ID then
  begin
    if IsGamingRole() then
    begin
      if not EnsureAppClosed('MoonlightOBS-Sender.exe', 'Moonlight OBS Sender', 'installing', WizardSilent()) then
      begin
        Result := False;
        Exit;
      end;
    end;
  end;

  if (ObsLocPage <> nil) and (CurPageID = ObsLocPage.ID) and IsStreamingRole() then
  begin
    if IsPortableObsSelected() then
    begin
      PortableDir := NormalizePortableObsDir(PortableDirEdit.Text);
      PortableDirEdit.Text := PortableDir;
      if (PortableDir = '') or (not DirExists(PortableDir)) then
      begin
        if not WizardSilent() then
          MsgBox(
            'Please choose an existing Portable OBS Studio root folder (the folder containing bin, data, and obs-plugins).',
            mbError, MB_OK);
        Result := False;
        Exit;
      end;
      if (not WizardSilent()) and (not FileExists(PortableDir + '\bin\64bit\obs64.exe')) then
      begin
        if MsgBox(
          'obs64.exe was not found inside:' + #13#10 + PortableDir + '\bin\64bit\' + #13#10 + #13#10 +
          'Make sure you selected your Portable OBS Studio root folder (the folder containing bin, data, and obs-plugins).' + #13#10 + #13#10 +
          'Install into this folder anyway?',
          mbConfirmation, MB_YESNO) <> IDYES then
        begin
          Result := False;
          Exit;
        end;
      end;
    end else
    begin
      if (not WizardSilent()) and (not IsObsInstalled()) then
      begin
        if MsgBox(
          'OBS Studio was not detected in Program Files on this PC.' + #13#10 + #13#10 +
          'If you use Portable OBS Studio (--portable), click No and choose "Portable OBS Studio folder" on this page instead.' + #13#10 + #13#10 +
          'Install to C:\ProgramData\obs-studio\plugins anyway?',
          mbConfirmation, MB_YESNO) <> IDYES then
        begin
          Result := False;
          Exit;
        end;
      end;
    end;

    if not EnsureAppClosed('obs64.exe', 'OBS Studio', 'installing', WizardSilent()) then
    begin
      Result := False;
      Exit;
    end;
  end;

  if (CurPageID = wpReady) and IsGamingRole() and (not IsSunshineInstalled()) then
  begin
    DownloadPage.Clear;
    // Third argument = expected SHA-256: Inno Setup aborts the download if the file does not match exactly.
    DownloadPage.Add('{#SunshineMsiUrl}', 'Sunshine-Installer.msi', '{#SunshineMsiSha256}');
    DownloadPage.Show;
    try
      try
        DownloadPage.Download;
        SunshineMsiDownloaded := True;
      except
        if DownloadPage.AbortedByUser then
        begin
          Result := False;
        end else
        begin
          MsgBox(
            'Could not download the official Sunshine installer automatically:' + #13#10 +
            GetExceptionMessage + #13#10 + #13#10 +
            'Moonlight OBS Sender will still be installed. You can install Sunshine manually from {#SunshineReleasesUrl} and re-open Moonlight OBS Sender.',
            mbInformation, MB_OK);
          SunshineMsiDownloaded := False;
        end;
      end;
    finally
      DownloadPage.Hide;
    end;
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpFinished) and IsStreamingRole() and (not IsGamingRole()) then
  begin
    WizardForm.FinishedLabel.Caption :=
      'Moonlight OBS has been installed for OBS Studio (supports OBS 31.1, 32, and 33).' + #13#10 + #13#10 +
      'Next step: open OBS Studio, click Tools -> Moonlight Settings (or add a Moonlight Source and right-click it -> Pair / Manage Gaming PC) to pair with your Gaming PC.';
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo,
  MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
var
  S: String;
begin
  S := 'Selected PC Role:' + NewLine;
  if IsBothSelected() then
    S := S + Space + 'Both (Streaming PC OBS Plugin + Gaming PC Sender)' + NewLine
  else if RolePage.SelectedValueIndex = 0 then
    S := S + Space + 'Streaming PC (OBS Studio 31.1 / 32 / 33 Plugin)' + NewLine
  else
    S := S + Space + 'Gaming PC (Sunshine Host + Moonlight OBS Sender)' + NewLine;

  if IsGamingRole() then
  begin
    S := S + NewLine + 'Gaming PC Host Setup:' + NewLine;
    if IsSunshineInstalled() then
      S := S + Space + 'Existing Sunshine installation detected (credentials will be preserved)' + NewLine
    else
      S := S + Space + 'Official Sunshine {#SunshineVersion} MSI will be downloaded (SHA-256 verified) and configured automatically' + NewLine;
    S := S + Space + 'Moonlight OBS Sender will be installed to Program Files' + NewLine;
  end;

  if IsStreamingRole() then
  begin
    if IsPortableObsSelected() then
    begin
      S := S + NewLine + 'OBS Studio Plugin Path (Portable OBS 31.1, 32, and 33):' + NewLine;
      S := S + Space + GetPortableObsBinDir('') + NewLine;
      S := S + Space + GetPortableObsLocaleDir('') + NewLine;
    end else
    begin
      S := S + NewLine + 'OBS Studio Plugin Path (OBS 31.1, 32, and 33):' + NewLine;
      S := S + Space + ExpandConstant('{commonappdata}\obs-studio\plugins\moonlight-obs') + NewLine;
    end;
  end;

  if MemoTasksInfo <> '' then
    S := S + NewLine + MemoTasksInfo;

  Result := S;
end;

function InitializeUninstall(): Boolean;
begin
  Result :=
    EnsureAppClosed('obs64.exe', 'OBS Studio', 'uninstalling', UninstallSilent()) and
    EnsureAppClosed('MoonlightOBS-Sender.exe', 'Moonlight OBS Sender', 'uninstalling', UninstallSilent());
end;

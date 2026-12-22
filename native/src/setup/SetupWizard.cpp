#include "setup/SetupWizard.h"

#include "core/I18n.h"
#include "core/Resources.h"
#include "core/Util.h"
#include "gfx/Theme.h"
#include "gfx/Window.h"

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <array>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <memory>
#include <string>
#include <utility>

namespace ot::setup {

std::wstring setupText(std::string_view key) {
    using Phrases = std::array<std::wstring_view, 11>;
    struct Phrase { std::string_view key; Phrases text; };
    static constexpr Phrase kSetupPhrases[] = {
        {"Install OmniTune", {L"Install OmniTune", L"OmniTune'u kur", L"OmniTune installieren", L"Instalar OmniTune", L"Installer OmniTune", L"Instalar OmniTune", L"Установить OmniTune", L"Установити OmniTune", L"Instal OmniTune", L"OmniTune をインストール", L"OmniTune 설치"}},
        {"Uninstall OmniTune", {L"Uninstall OmniTune", L"OmniTune'u kaldır", L"OmniTune deinstallieren", L"Desinstalar OmniTune", L"Désinstaller OmniTune", L"Desinstalar OmniTune", L"Удалить OmniTune", L"Видалити OmniTune", L"Hapus OmniTune", L"OmniTune をアンインストール", L"OmniTune 제거"}},
        {"Choose whether to keep your saved settings and music data.", {L"Choose whether to keep your saved settings and music data.", L"Kayıtlı ayarlarınızı ve müzik verilerinizi saklayıp saklamayacağınızı seçin.", L"Wählen Sie, ob Ihre Einstellungen und Musikdaten erhalten bleiben sollen.", L"Elige si quieres conservar tus ajustes y datos de música.", L"Choisissez de conserver ou non vos réglages et données musicales.", L"Escolha se deseja manter suas configurações e dados musicais.", L"Выберите, сохранить ли настройки и музыкальные данные.", L"Оберіть, чи зберегти налаштування та музичні дані.", L"Pilih apakah pengaturan dan data musik ingin disimpan.", L"設定と音楽データを保持するか選択してください。", L"설정과 음악 데이터를 보관할지 선택하세요."}},
        {"Choose the OmniTune installation folder", {L"Choose the OmniTune installation folder", L"OmniTune yükleme klasörünü seçin", L"OmniTune-Installationsordner auswählen", L"Elige la carpeta de instalación de OmniTune", L"Choisissez le dossier d’installation d’OmniTune", L"Escolha a pasta de instalação do OmniTune", L"Выберите папку установки OmniTune", L"Оберіть папку встановлення OmniTune", L"Pilih folder instalasi OmniTune", L"OmniTune のインストール フォルダーを選択", L"OmniTune 설치 폴더 선택"}},
        {"Install the native Windows app for your account.", {L"Install the native Windows app for your account.", L"Yerel Windows uygulamasını hesabınıza yükleyin.", L"Installieren Sie die native Windows-App für Ihr Konto.", L"Instala la aplicación nativa de Windows en tu cuenta.", L"Installez l’application Windows native pour votre compte.", L"Instale o aplicativo nativo do Windows para sua conta.", L"Установите приложение Windows для своей учетной записи.", L"Установіть програму Windows для свого облікового запису.", L"Pasang aplikasi Windows untuk akun Anda.", L"このアカウントに Windows アプリをインストールします。", L"이 계정에 Windows 앱을 설치합니다."}},
        {"Install location", {L"Install location", L"Yükleme konumu", L"Installationsort", L"Ubicación de instalación", L"Emplacement d’installation", L"Local de instalação", L"Папка установки", L"Місце встановлення", L"Lokasi instalasi", L"インストール先", L"설치 위치"}},
        {"Browse", {L"Browse", L"Göz at", L"Durchsuchen", L"Examinar", L"Parcourir", L"Procurar", L"Обзор", L"Огляд", L"Telusuri", L"参照", L"찾아보기"}},
        {"Create Start menu shortcut", {L"Create Start menu shortcut", L"Başlat menüsü kısayolu oluştur", L"Verknüpfung im Startmenü erstellen", L"Crear acceso directo en Inicio", L"Créer un raccourci dans le menu Démarrer", L"Criar atalho no menu Iniciar", L"Создать ярлык в меню «Пуск»", L"Створити ярлик у меню «Пуск»", L"Buat pintasan menu Start", L"スタート メニューにショートカットを作成", L"시작 메뉴 바로 가기 만들기"}},
        {"Create desktop shortcut", {L"Create desktop shortcut", L"Masaüstü kısayolu oluştur", L"Desktop-Verknüpfung erstellen", L"Crear acceso directo en el escritorio", L"Créer un raccourci sur le bureau", L"Criar atalho na área de trabalho", L"Создать ярлык на рабочем столе", L"Створити ярлик на робочому столі", L"Buat pintasan desktop", L"デスクトップにショートカットを作成", L"바탕 화면 바로 가기 만들기"}},
        {"Start OmniTune when I sign in", {L"Start OmniTune when I sign in", L"Oturum açtığımda OmniTune'u başlat", L"OmniTune bei der Anmeldung starten", L"Iniciar OmniTune al iniciar sesión", L"Lancer OmniTune à l’ouverture de session", L"Iniciar o OmniTune ao entrar", L"Запускать OmniTune при входе", L"Запускати OmniTune під час входу", L"Jalankan OmniTune saat saya masuk", L"サインイン時に OmniTune を起動", L"로그인할 때 OmniTune 시작"}},
        {"Your account data is kept unless you choose to remove it.", {L"Your account data is kept unless you choose to remove it.", L"Kaldırmayı seçmediğiniz sürece hesap verileriniz korunur.", L"Ihre Kontodaten bleiben erhalten, sofern Sie sie nicht entfernen.", L"Tus datos se conservarán, salvo que elijas eliminarlos.", L"Vos données seront conservées, sauf si vous choisissez de les supprimer.", L"Seus dados serão mantidos, a menos que você escolha removê-los.", L"Данные сохранятся, если вы не выберете их удаление.", L"Дані буде збережено, якщо ви не виберете їх видалення.", L"Data akun tetap tersimpan kecuali Anda memilih untuk menghapusnya.", L"削除を選択しない限り、アカウントのデータは保持されます。", L"삭제를 선택하지 않으면 계정 데이터가 유지됩니다."}},
        {"Also remove saved settings and data", {L"Also remove saved settings and data", L"Kayıtlı ayarları ve verileri de sil", L"Gespeicherte Einstellungen und Daten ebenfalls entfernen", L"Eliminar también los ajustes y datos guardados", L"Supprimer aussi les réglages et données enregistrés", L"Remover também configurações e dados salvos", L"Также удалить сохраненные настройки и данные", L"Також видалити збережені налаштування й дані", L"Hapus juga pengaturan dan data tersimpan", L"保存済みの設定とデータも削除", L"저장된 설정과 데이터도 삭제"}},
        {"This action cannot be undone.", {L"This action cannot be undone.", L"Bu işlem geri alınamaz.", L"Dieser Vorgang kann nicht rückgängig gemacht werden.", L"Esta acción no se puede deshacer.", L"Cette action est irréversible.", L"Esta ação não pode ser desfeita.", L"Это действие нельзя отменить.", L"Цю дію неможливо скасувати.", L"Tindakan ini tidak dapat dibatalkan.", L"この操作は取り消せません。", L"이 작업은 되돌릴 수 없습니다."}},
        {"Remove saved data too?", {L"Remove saved data too?", L"Kayıtlı veriler de silinsin mi?", L"Gespeicherte Daten ebenfalls entfernen?", L"¿Eliminar también los datos guardados?", L"Supprimer aussi les données enregistrées ?", L"Remover também os dados salvos?", L"Удалить сохраненные данные?", L"Також видалити збережені дані?", L"Hapus juga data tersimpan?", L"保存データも削除しますか？", L"저장된 데이터도 삭제할까요?"}},
        {"This permanently deletes settings, cache, history, and downloaded files for this account.", {L"This permanently deletes settings, cache, history, and downloaded files for this account.", L"Bu işlem bu hesaptaki ayarları, önbelleği, geçmişi ve indirilen dosyaları kalıcı olarak siler.", L"Dadurch werden Einstellungen, Cache, Verlauf und Downloads dieses Kontos dauerhaft gelöscht.", L"Se eliminarán permanentemente los ajustes, la caché, el historial y las descargas de esta cuenta.", L"Les réglages, le cache, l’historique et les téléchargements de ce compte seront supprimés définitivement.", L"As configurações, o cache, o histórico e os downloads desta conta serão excluídos permanentemente.", L"Настройки, кэш, история и загрузки этой учетной записи будут удалены навсегда.", L"Налаштування, кеш, історію та завантаження цього облікового запису буде видалено назавжди.", L"Pengaturan, cache, riwayat, dan unduhan akun ini akan dihapus permanen.", L"このアカウントの設定、キャッシュ、履歴、ダウンロードを完全に削除します。", L"이 계정의 설정, 캐시, 기록, 다운로드가 영구 삭제됩니다."}},
        {"Keep my data", {L"Keep my data", L"Verilerimi koru", L"Meine Daten behalten", L"Conservar mis datos", L"Conserver mes données", L"Manter meus dados", L"Сохранить мои данные", L"Зберегти мої дані", L"Simpan data saya", L"データを保持", L"데이터 유지"}},
        {"Remove data", {L"Remove data", L"Verileri sil", L"Daten entfernen", L"Eliminar datos", L"Supprimer les données", L"Remover dados", L"Удалить данные", L"Видалити дані", L"Hapus data", L"データを削除", L"데이터 삭제"}},
        {"Working", {L"Working", L"İşleniyor", L"Wird ausgeführt", L"En curso", L"En cours", L"Em andamento", L"Выполняется", L"Виконується", L"Memproses", L"処理中", L"작업 중"}},
        {"Retry", {L"Retry", L"Tekrar dene", L"Erneut versuchen", L"Reintentar", L"Réessayer", L"Tentar novamente", L"Повторить", L"Повторити", L"Coba lagi", L"再試行", L"다시 시도"}},
        {"Preparing installation…", {L"Preparing installation…", L"Yükleme hazırlanıyor…", L"Installation wird vorbereitet…", L"Preparando la instalación…", L"Préparation de l’installation…", L"Preparando a instalação…", L"Подготовка установки…", L"Підготовка встановлення…", L"Menyiapkan instalasi…", L"インストールを準備中…", L"설치 준비 중…"}},
        {"Preparing to uninstall…", {L"Preparing to uninstall…", L"Kaldırma hazırlanıyor…", L"Deinstallation wird vorbereitet…", L"Preparando la desinstalación…", L"Préparation de la désinstallation…", L"Preparando a desinstalação…", L"Подготовка удаления…", L"Підготовка видалення…", L"Menyiapkan penghapusan…", L"アンインストールを準備中…", L"제거 준비 중…"}},
        {"Canceling after the current step…", {L"Canceling after the current step…", L"Geçerli adımdan sonra iptal ediliyor…", L"Abbruch nach dem aktuellen Schritt…", L"Se cancelará al terminar este paso…", L"Annulation après l’étape en cours…", L"Cancelando após a etapa atual…", L"Отмена после текущего шага…", L"Скасування після поточного кроку…", L"Membatalkan setelah tahap ini…", L"現在の手順が終わった後にキャンセルします…", L"현재 단계를 마친 뒤 취소합니다…"}},
        {"Reading package metadata…", {L"Reading package metadata…", L"Paket bilgileri okunuyor…", L"Paketmetadaten werden gelesen…", L"Leyendo los metadatos del paquete…", L"Lecture des métadonnées du package…", L"Lendo os metadados do pacote…", L"Чтение метаданных пакета…", L"Читання метаданих пакета…", L"Membaca metadata paket…", L"パッケージ情報を読み込み中…", L"패키지 정보를 읽는 중…"}},
        {"Verifying package integrity…", {L"Verifying package integrity…", L"Paket bütünlüğü doğrulanıyor…", L"Paketintegrität wird geprüft…", L"Verificando la integridad del paquete…", L"Vérification de l’intégrité du package…", L"Verificando a integridade do pacote…", L"Проверка целостности пакета…", L"Перевірка цілісності пакета…", L"Memverifikasi integritas paket…", L"パッケージの整合性を確認中…", L"패키지 무결성을 확인하는 중…"}},
        {"Verifying package checksum…", {L"Verifying package checksum…", L"Paket sağlama toplamı doğrulanıyor…", L"Paketprüfsumme wird geprüft…", L"Verificando la suma de comprobación…", L"Vérification de la somme de contrôle…", L"Verificando a soma de verificação…", L"Проверка контрольной суммы пакета…", L"Перевірка контрольної суми пакета…", L"Memverifikasi checksum paket…", L"パッケージのチェックサムを確認中…", L"패키지 체크섬을 확인하는 중…"}},
        {"Extracting OmniTune files…", {L"Extracting OmniTune files…", L"OmniTune dosyaları çıkarılıyor…", L"OmniTune-Dateien werden entpackt…", L"Extrayendo los archivos de OmniTune…", L"Extraction des fichiers OmniTune…", L"Extraindo os arquivos do OmniTune…", L"Распаковка файлов OmniTune…", L"Розпакування файлів OmniTune…", L"Mengekstrak berkas OmniTune…", L"OmniTune のファイルを展開中…", L"OmniTune 파일을 추출하는 중…"}},
        {"Closing OmniTune before updating…", {L"Closing OmniTune before updating…", L"Güncelleme öncesi OmniTune kapatılıyor…", L"OmniTune wird vor dem Update geschlossen…", L"Cerrando OmniTune antes de actualizar…", L"Fermeture d’OmniTune avant la mise à jour…", L"Fechando o OmniTune antes de atualizar…", L"Закрытие OmniTune перед обновлением…", L"Закриття OmniTune перед оновленням…", L"Menutup OmniTune sebelum pembaruan…", L"更新の前に OmniTune を終了中…", L"업데이트 전에 OmniTune을 닫는 중…"}},
        {"Installing application files…", {L"Installing application files…", L"Uygulama dosyaları yükleniyor…", L"Anwendungsdateien werden installiert…", L"Instalando los archivos de la aplicación…", L"Installation des fichiers de l’application…", L"Instalando os arquivos do aplicativo…", L"Установка файлов приложения…", L"Встановлення файлів програми…", L"Memasang berkas aplikasi…", L"アプリのファイルをインストール中…", L"앱 파일을 설치하는 중…"}},
        {"Closing OmniTune…", {L"Closing OmniTune…", L"OmniTune kapatılıyor…", L"OmniTune wird geschlossen…", L"Cerrando OmniTune…", L"Fermeture d’OmniTune…", L"Fechando o OmniTune…", L"Закрытие OmniTune…", L"Закриття OmniTune…", L"Menutup OmniTune…", L"OmniTune を終了中…", L"OmniTune을 닫는 중…"}},
        {"Removing application files…", {L"Removing application files…", L"Uygulama dosyaları kaldırılıyor…", L"Anwendungsdateien werden entfernt…", L"Eliminando los archivos de la aplicación…", L"Suppression des fichiers de l’application…", L"Removendo os arquivos do aplicativo…", L"Удаление файлов приложения…", L"Видалення файлів програми…", L"Menghapus berkas aplikasi…", L"アプリのファイルを削除中…", L"앱 파일을 제거하는 중…"}},
        {"Removing OmniTune and saved data…", {L"Removing OmniTune and saved data…", L"OmniTune ve kayıtlı veriler kaldırılıyor…", L"OmniTune und gespeicherte Daten werden entfernt…", L"Eliminando OmniTune y los datos guardados…", L"Suppression d’OmniTune et des données enregistrées…", L"Removendo o OmniTune e os dados salvos…", L"Удаление OmniTune и сохраненных данных…", L"Видалення OmniTune та збережених даних…", L"Menghapus OmniTune dan data tersimpan…", L"OmniTune と保存データを削除中…", L"OmniTune과 저장된 데이터를 제거하는 중…"}},
        {"OmniTune was removed.", {L"OmniTune was removed.", L"OmniTune kaldırıldı.", L"OmniTune wurde entfernt.", L"OmniTune se ha eliminado.", L"OmniTune a été supprimé.", L"O OmniTune foi removido.", L"OmniTune удален.", L"OmniTune видалено.", L"OmniTune telah dihapus.", L"OmniTune を削除しました。", L"OmniTune을 제거했습니다."}},
        {"OmniTune was removed. Windows will remove its setup helper after you restart.", {L"OmniTune was removed. Windows will remove its setup helper after you restart.", L"OmniTune kaldırıldı. Windows kurulum yardımcısını yeniden başlatınca silecek.", L"OmniTune wurde entfernt. Windows löscht das Setup-Programm nach einem Neustart.", L"OmniTune se eliminó. Windows quitará el instalador al reiniciar.", L"OmniTune a été supprimé. Windows supprimera l’assistant d’installation au redémarrage.", L"O OmniTune foi removido. O Windows excluirá o instalador após reiniciar.", L"OmniTune удален. Windows удалит программу установки после перезагрузки.", L"OmniTune видалено. Windows видалить помічник встановлення після перезапуску.", L"OmniTune telah dihapus. Windows akan menghapus pemasang setelah dimulai ulang.", L"OmniTune を削除しました。セットアップ補助プログラムは再起動後に削除されます。", L"OmniTune을 제거했습니다. 설치 도우미는 다시 시작한 뒤 Windows에서 삭제합니다."}},
        {"OmniTune is installed and ready.", {L"OmniTune is installed and ready.", L"OmniTune yüklendi ve kullanıma hazır.", L"OmniTune ist installiert und bereit.", L"OmniTune está instalado y listo.", L"OmniTune est installé et prêt.", L"O OmniTune está instalado e pronto.", L"OmniTune установлен и готов к работе.", L"OmniTune встановлено й готово до роботи.", L"OmniTune siap digunakan.", L"OmniTune をインストールしました。", L"OmniTune 설치가 완료되었습니다."}},
    };
    const auto& language = ot::core::I18n::get().current();
    static constexpr std::array<std::string_view, 11> kLanguages{
        "en", "tr", "de", "es", "fr", "pt", "ru", "uk", "id", "ja", "ko"};
    const auto code = std::find(kLanguages.begin(), kLanguages.end(), language);
    if (code != kLanguages.end()) {
        const auto languageIndex = static_cast<std::size_t>(code - kLanguages.begin());
        for (const auto& phrase : kSetupPhrases) {
            if (phrase.key == key) return std::wstring(phrase.text[languageIndex]);
        }
    }
    return ot::core::toWide(ot::core::I18n::get().tr(key));
}

namespace {

using Microsoft::WRL::ComPtr;
using ot::gfx::Color;
using ot::gfx::Rect;
using ot::gfx::Renderer;
using ot::gfx::TextAlign;
using ot::gfx::TextFont;
using ot::gfx::Window;

constexpr UINT_PTR kAnimTimerId = 0x5E70;
constexpr double kPi = 3.14159265358979323846;

enum class PageKind { Welcome, Uninstall, Progress, Done, Error };
enum class StepState { Pending, Active, Done };

struct SetupPalette {
    bool isLight = false;
    Color bgLeft;
    Color bgRight;
    Color bgSunken;
    Color bgElevated;
    Color leftBorder;
    Color fgPrimary;
    Color fgSecondary;
    Color fgTertiary;
    Color accent;
    Color accentHover;
    Color accentPressed;
    Color onAccent;
    Color error;
    Color hairSubtle;
    Color hairDefault;
    Color hairStrong;
    Color hairControl;
};

Color fromRgb(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, a};
}

Color lerpColor(const Color& a, const Color& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

D2D1_COLOR_F toD2D(const Color& c) { return {c.r, c.g, c.b, c.a}; }
D2D1_POINT_2F pt(float x, float y) { return D2D1::Point2F(x, y); }

SetupPalette makePalette(bool light) {
    SetupPalette p;
    p.isLight = light;
    p.error = fromRgb(0xFF, 0x5C, 0x5C);
    if (light) {
        p.bgLeft = fromRgb(0xF1, 0xF2, 0xF5);
        p.bgRight = fromRgb(0xFA, 0xFA, 0xFC);
        p.bgSunken = fromRgb(0xE8, 0xE9, 0xEE);
        p.bgElevated = fromRgb(0xFF, 0xFF, 0xFF);
        p.fgPrimary = fromRgb(0x11, 0x12, 0x16);
        p.fgSecondary = fromRgb(0x52, 0x54, 0x5E);
        p.fgTertiary = fromRgb(0x78, 0x7A, 0x85);
        p.accent = fromRgb(0x18, 0x18, 0x1F);
        p.accentHover = fromRgb(0x2D, 0x2D, 0x38);
        p.accentPressed = fromRgb(0x0E, 0x0E, 0x12);
        p.onAccent = fromRgb(0xFF, 0xFF, 0xFF);
        p.hairSubtle = fromRgb(0x11, 0x12, 0x16, 18.0f / 255.0f);
        p.hairDefault = fromRgb(0x11, 0x12, 0x16, 34.0f / 255.0f);
        p.hairStrong = fromRgb(0x11, 0x12, 0x16, 56.0f / 255.0f);
        p.hairControl = fromRgb(0x11, 0x12, 0x16, 48.0f / 255.0f);
        p.leftBorder = p.hairSubtle;
    } else {
        p.bgLeft = fromRgb(0x05, 0x05, 0x07);
        p.bgRight = fromRgb(0x0D, 0x0D, 0x10);
        p.bgSunken = fromRgb(0x06, 0x06, 0x08);
        p.bgElevated = fromRgb(0x18, 0x18, 0x1E);
        p.leftBorder = fromRgb(0x1A, 0x1A, 0x22);
        p.fgPrimary = fromRgb(0xF4, 0xF5, 0xF7);
        p.fgSecondary = fromRgb(0xA1, 0xA3, 0xAA);
        p.fgTertiary = fromRgb(0x68, 0x6A, 0x72);
        p.accent = fromRgb(0xE8, 0xE8, 0xEB);
        p.accentHover = fromRgb(0xFF, 0xFF, 0xFF);
        p.accentPressed = fromRgb(0xC8, 0xC8, 0xCE);
        p.onAccent = fromRgb(0x08, 0x08, 0x0A);
        p.hairSubtle = fromRgb(0xF4, 0xF5, 0xF7, 18.0f / 255.0f);
        p.hairDefault = fromRgb(0xF4, 0xF5, 0xF7, 34.0f / 255.0f);
        p.hairStrong = fromRgb(0xF4, 0xF5, 0xF7, 56.0f / 255.0f);
        p.hairControl = fromRgb(0xF4, 0xF5, 0xF7, 48.0f / 255.0f);
    }
    return p;
}

bool systemUsesLightTheme() {
    DWORD val = 1;
    DWORD cb = sizeof(val);
    const LSTATUS st = ::RegGetValueW(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &cb);
    return st == ERROR_SUCCESS && val == 1;
}

void readUserPreferences(bool& outDarkTheme, bool& outReduceMotion) {
    outDarkTheme = !systemUsesLightTheme();
    BOOL clientAnim = TRUE;
    ::SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAnim, 0);
    outReduceMotion = clientAnim == FALSE;

    wchar_t localApp[MAX_PATH]{};
    if (SUCCEEDED(::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localApp))) {
        const auto raw = ot::core::readFileUtf8(std::filesystem::path(localApp) / L"OmniTune" / L"settings.json");
        if (raw) {
            const auto posTheme = raw->find("\"theme\"");
            if (posTheme != std::string::npos) {
                const auto sub = std::string_view(*raw).substr(posTheme, (std::min<std::size_t>)(40, raw->size() - posTheme));
                if (sub.find("light") != std::string_view::npos || sub.find(": 1") != std::string_view::npos)
                    outDarkTheme = false;
                else if (sub.find("dark") != std::string_view::npos || sub.find(": 2") != std::string_view::npos)
                    outDarkTheme = true;
            }
            const auto posRm = raw->find("\"reduceMotion\"");
            if (posRm != std::string::npos) {
                const auto sub = std::string_view(*raw).substr(posRm, (std::min<std::size_t>)(32, raw->size() - posRm));
                if (sub.find("true") != std::string_view::npos) outReduceMotion = true;
            }
        }
    }
}

std::wstring tr(std::string_view key) { return setupText(key); }

std::wstring upperWide(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
    }
    return s;
}

std::wstring formatSizeMb(uint64_t bytes) {
    if (bytes == 0) bytes = 26'000'000ULL;
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    wchar_t buf[64]{};
    if (mb >= 1024.0) std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.2f GB", mb / 1024.0);
    else std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.1f MB", mb);
    return buf;
}

std::wstring fitPathMiddle(const std::wstring& path, std::size_t maxChars) {
    if (path.size() <= maxChars || maxChars < 10) return path;
    const std::size_t head = (maxChars - 3) / 2;
    const std::size_t tail = maxChars - 3 - head;
    return path.substr(0, head) + L"..." + path.substr(path.size() - tail);
}

int64_t queryFreeBytes(const std::filesystem::path& dir) {
    std::filesystem::path probe = dir;
    std::error_code ec;
    while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
        auto parent = probe.parent_path();
        if (parent == probe) break;
        probe = std::move(parent);
    }
    if (probe.empty()) return -1;
    ULARGE_INTEGER avail{};
    if (!::GetDiskFreeSpaceExW(probe.c_str(), &avail, nullptr, nullptr)) return -1;
    return static_cast<int64_t>(avail.QuadPart);
}

bool isDirectoryUserWritable(const std::filesystem::path& dir) {
    if (dir.empty()) return false;
    std::filesystem::path probe = dir;
    std::error_code ec;
    while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
        auto parent = probe.parent_path();
        if (parent == probe) break;
        probe = std::move(parent);
    }
    if (probe.empty()) return false;
    const std::wstring upper = upperWide(dir.wstring());
    if (upper.find(L"\\PROGRAM FILES") != std::wstring::npos || upper.find(L"\\WINDOWS\\") != std::wstring::npos) {
        return false;
    }
    return true;
}

double steadySeconds() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        ::QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(freq.QuadPart);
}

// Loads logo/omnitune-logo.png and performs Theme.cs circular alpha-cleaning into premultiplied PBGRA.
ComPtr<ID2D1Bitmap1> createAlphaCleanedLogoBitmap(ID2D1DeviceContext* dc) {
    if (!dc) return nullptr;
    const std::string_view rawPng = ot::core::resources::load(L"logo/omnitune-logo.png");
    if (rawPng.empty()) return nullptr;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return nullptr;

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return nullptr;
    if (FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(rawPng.data())),
                                            static_cast<DWORD>(rawPng.size()))))
        return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)))
        return nullptr;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter))) return nullptr;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return nullptr;

    UINT w = 0, h = 0;
    if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0) return nullptr;
    const UINT stride = w * 4;
    std::vector<uint8_t> px(static_cast<std::size_t>(h) * stride);
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(px.size()), px.data()))) return nullptr;

    const double cx = (static_cast<double>(w) - 1.0) * 0.5;
    const double cy = (static_cast<double>(h) - 1.0) * 0.5;
    const double maxR = static_cast<double>((std::min)(w, h)) * 0.48;

    for (UINT y = 0; y < h; ++y) {
        for (UINT x = 0; x < w; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
            const uint8_t b = px[idx];
            const uint8_t g = px[idx + 1];
            const uint8_t r = px[idx + 2];
            const int lum = (std::max)({static_cast<int>(r), static_cast<int>(g), static_cast<int>(b)});
            const double dx = static_cast<double>(x) - cx;
            const double dy = static_cast<double>(y) - cy;
            const double dist = std::sqrt(dx * dx + dy * dy);
            if (dist > maxR || lum <= 6) {
                px[idx] = px[idx + 1] = px[idx + 2] = px[idx + 3] = 0;
                continue;
            }
            double alphaNorm = std::clamp((static_cast<double>(lum) - 8.0) / 42.0, 0.0, 1.0);
            if (dist > maxR * 0.86) {
                const double rimFade = 1.0 - (dist - maxR * 0.86) / (maxR * 0.14);
                alphaNorm *= std::clamp(rimFade, 0.0, 1.0);
            }
            const uint8_t a = static_cast<uint8_t>(std::llround(alphaNorm * 255.0));
            const double s = static_cast<double>(a) / 255.0;
            px[idx] = static_cast<uint8_t>(std::clamp(std::llround(b * s), 0LL, 255LL));
            px[idx + 1] = static_cast<uint8_t>(std::clamp(std::llround(g * s), 0LL, 255LL));
            px[idx + 2] = static_cast<uint8_t>(std::clamp(std::llround(r * s), 0LL, 255LL));
            px[idx + 3] = a;
        }
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(w, h), px.data(), stride, &props, &bmp))) return nullptr;
    return bmp;
}

void drawTextCenteredY(Renderer& r, std::wstring_view text, const Rect& box, float fontSize, const Color& color,
                       TextAlign align = TextAlign::Left, bool bold = false, TextFont font = TextFont::Interface,
                       bool light = false) {
    const float lineH = fontSize * 1.32f;
    const float top = box.top + (box.height() - lineH) * 0.5f;
    r.drawText(text, {box.left, top, box.right, top + lineH + 2.0f}, fontSize, color, align, bold, false, font, light);
}

void drawFolderVector(ID2D1DeviceContext* dc, const Rect& bounds, const Color& strokeColor) {
    if (!dc) return;
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    if (!factory) return;
    ComPtr<ID2D1PathGeometry> path;
    if (FAILED(factory->CreatePathGeometry(&path))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(&sink))) return;
    const float sx = bounds.width() / 15.0f;
    const float sy = bounds.height() / 14.0f;
    auto P = [&](float x, float y) { return D2D1::Point2F(bounds.left + x * sx, bounds.top + y * sy); };
    sink->BeginFigure(P(1.5f, 2.0f), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine(P(5.8f, 2.0f));
    sink->AddLine(P(7.2f, 3.6f));
    sink->AddLine(P(13.5f, 3.6f));
    sink->AddLine(P(13.5f, 12.0f));
    sink->AddLine(P(1.5f, 12.0f));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(dc->CreateSolidColorBrush(toD2D(strokeColor), &brush))) {
        dc->DrawGeometry(path.Get(), brush.Get(), 1.3f);
    }
}

void drawDownloadVector(ID2D1DeviceContext* dc, const Rect& bounds, const Color& color) {
    if (!dc) return;
    const float sx = bounds.width() / 14.0f;
    const float sy = bounds.height() / 14.0f;
    auto P = [&](float x, float y) { return D2D1::Point2F(bounds.left + x * sx, bounds.top + y * sy); };
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    ComPtr<ID2D1StrokeStyle> roundStyle;
    if (factory) {
        const auto props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        factory->CreateStrokeStyle(&props, nullptr, 0, &roundStyle);
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(dc->CreateSolidColorBrush(toD2D(color), &brush))) return;
    dc->DrawLine(P(7.0f, 1.8f), P(7.0f, 9.6f), brush.Get(), 1.5f, roundStyle.Get());
    dc->DrawLine(P(3.6f, 6.4f), P(7.0f, 9.9f), brush.Get(), 1.5f, roundStyle.Get());
    dc->DrawLine(P(10.4f, 6.4f), P(7.0f, 9.9f), brush.Get(), 1.5f, roundStyle.Get());
    dc->DrawLine(P(2.4f, 12.2f), P(11.6f, 12.2f), brush.Get(), 1.5f, roundStyle.Get());
}

void drawTrashVector(ID2D1DeviceContext* dc, const Rect& bounds, const Color& color) {
    if (!dc) return;
    const float sx = bounds.width() / 14.0f;
    const float sy = bounds.height() / 14.0f;
    auto P = [&](float x, float y) { return D2D1::Point2F(bounds.left + x * sx, bounds.top + y * sy); };
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    ComPtr<ID2D1StrokeStyle> roundStyle;
    if (factory) {
        const auto props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        factory->CreateStrokeStyle(&props, nullptr, 0, &roundStyle);
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(dc->CreateSolidColorBrush(toD2D(color), &brush))) return;
    dc->DrawLine(P(2.8f, 4.0f), P(11.2f, 4.0f), brush.Get(), 1.4f, roundStyle.Get());
    dc->DrawLine(P(5.0f, 4.0f), P(5.0f, 2.3f), brush.Get(), 1.4f, roundStyle.Get());
    dc->DrawLine(P(5.0f, 2.3f), P(9.0f, 2.3f), brush.Get(), 1.4f, roundStyle.Get());
    dc->DrawLine(P(9.0f, 2.3f), P(9.0f, 4.0f), brush.Get(), 1.4f, roundStyle.Get());
    dc->DrawLine(P(4.0f, 4.0f), P(4.6f, 12.2f), brush.Get(), 1.4f, roundStyle.Get());
    dc->DrawLine(P(4.6f, 12.2f), P(9.4f, 12.2f), brush.Get(), 1.4f, roundStyle.Get());
    dc->DrawLine(P(9.4f, 12.2f), P(10.0f, 4.0f), brush.Get(), 1.4f, roundStyle.Get());
}

void drawPlayVector(ID2D1DeviceContext* dc, const Rect& bounds, const Color& color) {
    if (!dc) return;
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    if (!factory) return;
    ComPtr<ID2D1PathGeometry> path;
    if (FAILED(factory->CreatePathGeometry(&path))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(&sink))) return;
    const float sx = bounds.width() / 14.0f;
    const float sy = bounds.height() / 14.0f;
    auto P = [&](float x, float y) { return D2D1::Point2F(bounds.left + x * sx, bounds.top + y * sy); };
    sink->BeginFigure(P(4.0f, 2.5f), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(P(11.5f, 7.0f));
    sink->AddLine(P(4.0f, 11.5f));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(dc->CreateSolidColorBrush(toD2D(color), &brush))) dc->FillGeometry(path.Get(), brush.Get());
}

void drawCheckVector(ID2D1DeviceContext* dc, float cx, float cy, float scale, const Color& color, float thickness) {
    if (!dc) return;
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    ComPtr<ID2D1StrokeStyle> roundStyle;
    if (factory) {
        const auto props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        factory->CreateStrokeStyle(&props, nullptr, 0, &roundStyle);
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(dc->CreateSolidColorBrush(toD2D(color), &brush))) return;
    dc->DrawLine(pt(cx - 4.0f * scale, cy + 0.3f * scale), pt(cx - 1.0f * scale, cy + 3.5f * scale),
                 brush.Get(), thickness, roundStyle.Get());
    dc->DrawLine(pt(cx - 1.0f * scale, cy + 3.5f * scale), pt(cx + 4.5f * scale, cy - 3.0f * scale),
                 brush.Get(), thickness, roundStyle.Get());
}

struct Wizard {
    SetupWizardOptions input;
    SetupOperationFn operation;
    SetupWizardResult result;
    Window window;

    PageKind page = PageKind::Welcome;
    bool done = false;
    bool working = false;
    bool confirmingDataRemoval = false;
    bool dataRemovalConfirmed = false;
    bool statusIsError = false;
    bool cancelRequested = false;
    bool dirWritable = true;
    int64_t freeBytes = -1;

    int focus = 0;
    int progress = 0;
    std::wstring status;

    // Animation state (60fps frame-rate independent)
    double lastTickSec = 0.0;
    double dialTargetProgress = 0.0;
    double dialShownProgress = 0.0;
    double dialTargetSpinRps = 0.08;
    double dialSpinRps = 0.08;
    double dialAngleDeg = 0.0;
    double dialTargetBadge = 0.0;
    double dialShownBadge = 0.0;
    bool dialFailed = false;
    bool dialProgressMode = false;
    bool snapScreenshot = false;

    double wavyTarget = 0.0;
    double wavyShown = 0.0;
    double wavyFrozenPhase = 0.8;

    std::array<double, 4> switchAnimT{{1.0, 0.0, 0.0, 1.0}};
    double keepSwitchAnimT = 1.0;

    double pageAnimT = 1.0;
    float hoverX = -1.0f;
    float hoverY = -1.0f;
    float pressedX = -1.0f;
    float pressedY = -1.0f;
    bool pointerDown = false;

    ComPtr<ID2D1Bitmap1> cleanLogoBitmap;
    uint64_t cleanLogoGen = ~0ULL;

    Wizard(SetupWizardOptions value, SetupOperationFn action)
        : input(std::move(value)), operation(std::move(action)) {
        result.installDirectory = input.installDirectory;
        result.startMenu = input.startMenu;
        result.desktop = input.desktop;
        result.autostart = input.autostart;
        result.launchWhenDone = input.launchWhenDone;
        result.removeData = input.removeData;
        readUserPreferences(result.darkTheme, result.reduceMotion);

        page = input.uninstall ? PageKind::Uninstall : PageKind::Welcome;
        syncDirectoryStats();
        switchAnimT[0] = result.startMenu ? 1.0 : 0.0;
        switchAnimT[1] = result.desktop ? 1.0 : 0.0;
        switchAnimT[2] = result.autostart ? 1.0 : 0.0;
        switchAnimT[3] = result.launchWhenDone ? 1.0 : 0.0;
        keepSwitchAnimT = result.removeData ? 0.0 : 1.0;
        lastTickSec = steadySeconds();
        updateDialTargets();
    }

    void syncDirectoryStats() {
        dirWritable = isDirectoryUserWritable(result.installDirectory);
        freeBytes = queryFreeBytes(result.installDirectory);
    }

    void updateDialTargets() {
        if (page == PageKind::Progress) {
            dialProgressMode = true;
            dialFailed = false;
            dialTargetProgress = static_cast<double>(progress) / 100.0;
            dialTargetSpinRps = (input.uninstall || result.requestedUninstall) ? -0.42 : 0.52;
            dialTargetBadge = 0.0;
        } else if (page == PageKind::Done) {
            dialProgressMode = false;
            dialFailed = false;
            dialTargetProgress = (input.uninstall || result.requestedUninstall) ? 0.0 : 1.0;
            dialTargetSpinRps = 0.0;
            dialTargetBadge = 1.0;
        } else if (page == PageKind::Error) {
            dialProgressMode = false;
            dialFailed = true;
            dialTargetProgress = 0.0;
            dialTargetSpinRps = 0.0;
            dialTargetBadge = 1.0;
        } else {
            dialProgressMode = false;
            dialFailed = false;
            dialTargetProgress = 0.0;
            dialTargetSpinRps = 0.08;
            dialTargetBadge = 0.0;
        }
    }

    void switchPage(PageKind next, bool animate = true) {
        page = next;
        working = (page == PageKind::Progress);
        pageAnimT = (animate && !result.reduceMotion && !snapScreenshot) ? 0.0 : 1.0;
        updateDialTargets();
        if (next == PageKind::Welcome) focus = 0;
        else if (next == PageKind::Uninstall) focus = 0;
        else if (next == PageKind::Done || next == PageKind::Error) focus = 1;
        syncAnimTimer();
    }

    void syncAnimTimer() {
        if (!window.hwnd()) return;
        const bool needTimer = !snapScreenshot && !result.reduceMotion && !done;
        if (needTimer) {
            ::SetTimer(window.hwnd(), kAnimTimerId, 16, nullptr);
        } else {
            ::KillTimer(window.hwnd(), kAnimTimerId);
        }
    }

    void applyDwmWindowTheme() {
        if (!window.hwnd()) return;
        const BOOL dark = result.darkTheme ? TRUE : FALSE;
        ::DwmSetWindowAttribute(window.hwnd(), 20, &dark, sizeof(dark));
        const int round = 2; // DWMWCP_ROUND
        ::DwmSetWindowAttribute(window.hwnd(), 33, &round, sizeof(round));
    }

    void ensureCleanLogo(Renderer& r) {
        if (cleanLogoGen == r.generation() && cleanLogoBitmap) return;
        cleanLogoBitmap = createAlphaCleanedLogoBitmap(r.d2dContext());
        cleanLogoGen = r.generation();
    }

    void stepAnimations() {
        const double now = steadySeconds();
        const double dt = std::clamp(now - lastTickSec, 0.0, 0.05);
        lastTickSec = now;

        if (result.reduceMotion || snapScreenshot) {
            dialShownProgress = dialTargetProgress;
            dialSpinRps = 0.0;
            dialShownBadge = dialTargetBadge;
            wavyShown = wavyTarget;
            pageAnimT = 1.0;
            switchAnimT[0] = result.startMenu ? 1.0 : 0.0;
            switchAnimT[1] = result.desktop ? 1.0 : 0.0;
            switchAnimT[2] = result.autostart ? 1.0 : 0.0;
            switchAnimT[3] = result.launchWhenDone ? 1.0 : 0.0;
            keepSwitchAnimT = result.removeData ? 0.0 : 1.0;
            return;
        }

        const double kProg = 1.0 - std::exp(-dt * 9.0);
        const double kSpin = 1.0 - std::exp(-dt * 4.5);
        const double kBadge = 1.0 - std::exp(-dt * 11.0);
        const double kSwitch = 1.0 - std::exp(-dt * 18.0);
        const double kPage = 1.0 - std::exp(-dt * 14.0);

        dialShownProgress += (dialTargetProgress - dialShownProgress) * kProg;
        dialSpinRps += (dialTargetSpinRps - dialSpinRps) * kSpin;
        dialShownBadge += (dialTargetBadge - dialShownBadge) * kBadge;
        if (std::fabs(dialSpinRps) > 0.0005) {
            dialAngleDeg = std::fmod(dialAngleDeg + dt * dialSpinRps * 360.0, 360.0);
            if (dialAngleDeg < 0.0) dialAngleDeg += 360.0;
        }

        wavyShown += (wavyTarget - wavyShown) * kProg;
        if (pageAnimT < 0.999) {
            pageAnimT += (1.0 - pageAnimT) * kPage;
            if (pageAnimT > 0.995) pageAnimT = 1.0;
        }
        const std::array<double, 4> targets{
            result.startMenu ? 1.0 : 0.0,
            result.desktop ? 1.0 : 0.0,
            result.autostart ? 1.0 : 0.0,
            result.launchWhenDone ? 1.0 : 0.0,
        };
        for (std::size_t i = 0; i < 4; ++i) switchAnimT[i] += (targets[i] - switchAnimT[i]) * kSwitch;
        const double keepTarget = result.removeData ? 0.0 : 1.0;
        keepSwitchAnimT += (keepTarget - keepSwitchAnimT) * kSwitch;
    }

    // ---- Shared Layout Rects (800 x 620 DIPs) ----
    Rect titleMinRect(float w) const { return {w - 88.0f, 6.0f, w - 48.0f, 34.0f}; }
    Rect titleCloseRect(float w) const { return {w - 48.0f, 6.0f, w - 8.0f, 34.0f}; }
    Rect titleThemePillRect(float w) const { return {w - 178.0f, 9.0f, w - 134.0f, 31.0f}; }
    Rect titleMotionPillRect(float w) const { return {w - 130.0f, 9.0f, w - 92.0f, 31.0f}; }

    static constexpr float kLeftPanelW = 320.0f;
    static constexpr float kContentLeft = kLeftPanelW + 48.0f; // 368
    static constexpr float kContentTop = 72.0f;
    Rect contentRect(float w, float h) const { return {kContentLeft, kContentTop, w - 40.0f, h - 24.0f}; }

    Rect changeFolderBtnRect(const Rect& c, float topOffset = 174.0f) const {
        return {c.right - 114.0f, c.top + topOffset, c.right, c.top + topOffset + 40.0f};
    }
    Rect folderBoxRect(const Rect& c, bool hasChangeBtn, float topOffset = 174.0f) const {
        return {c.left, c.top + topOffset, hasChangeBtn ? c.right - 122.0f : c.right, c.top + topOffset + 40.0f};
    }
    Rect optionRowRect(const Rect& c, int rowIndex) const {
        const float top = c.top + 252.0f + static_cast<float>(rowIndex) * 40.0f;
        return {c.left, top, c.right, top + 40.0f};
    }
    Rect welcomeUninstallRect(const Rect& c) const {
        return {c.left, c.bottom - 40.0f, c.left + 124.0f, c.bottom};
    }
    Rect footerCancelRect(const Rect& c) const {
        return {c.right - 224.0f, c.bottom - 40.0f, c.right - 132.0f, c.bottom};
    }
    Rect footerPrimaryRect(const Rect& c, float width = 124.0f) const {
        return {c.right - width, c.bottom - 40.0f, c.right, c.bottom};
    }
    Rect uninstallKeepRowRect(const Rect& c) const {
        return {c.left, c.top + 252.0f, c.right, c.top + 334.0f};
    }

    bool isHovered(const Rect& rect) const { return !pointerDown && rect.contains(hoverX, hoverY); }
    bool isPressed(const Rect& rect) const {
        return pointerDown && rect.contains(pressedX, pressedY) && rect.contains(hoverX, hoverY);
    }

    void paintButtonPill(Renderer& r, ID2D1DeviceContext* dc, const SetupPalette& p, const Rect& rect,
                         const std::wstring& label, int kind /*0=Primary,1=Secondary,2=Ghost,3=DestrGhost,4=DestrSolid*/,
                         bool focused, bool enabled, int iconKind /*0=None,1=Folder,2=Download,3=Trash,4=Play*/) {
        const bool hov = enabled && isHovered(rect);
        const bool prs = enabled && isPressed(rect);
        Color bg{0, 0, 0, 0};
        Color border{0, 0, 0, 0};
        Color fg = p.fgPrimary;
        float borderW = 1.0f;
        float alpha = enabled ? 1.0f : 0.42f;

        if (kind == 0) {
            bg = prs ? p.accentPressed : hov ? p.accentHover : p.accent;
            border = focused ? p.fgPrimary : bg;
            fg = p.onAccent;
            borderW = focused ? 1.5f : 0.0f;
        } else if (kind == 1) {
            bg = prs ? (p.isLight ? fromRgb(0xDC, 0xDD, 0xE5) : fromRgb(0x26, 0x26, 0x30))
                     : hov ? (p.isLight ? fromRgb(0xE4, 0xE5, 0xEC) : fromRgb(0x1D, 0x1D, 0x24))
                           : (p.isLight ? fromRgb(0xED, 0xEE, 0xF3) : fromRgb(0x14, 0x14, 0x18));
            border = focused ? p.accent : (hov ? fromRgb(0x46, 0x46, 0x54, p.isLight ? 0.35f : 1.0f) : fromRgb(0x2D, 0x2D, 0x36, p.isLight ? 0.25f : 1.0f));
            fg = p.fgPrimary;
            borderW = focused ? 1.5f : 1.0f;
        } else if (kind == 2) {
            bg = hov ? fromRgb(0xF4, 0xF5, 0xF7, p.isLight ? 0.08f : 0.07f) : Color{0, 0, 0, 0};
            border = focused ? p.accent : Color{0, 0, 0, 0};
            fg = hov ? p.fgPrimary : p.fgSecondary;
            borderW = focused ? 1.5f : 0.0f;
        } else if (kind == 3) {
            bg = hov ? p.error.withAlpha(0.10f) : Color{0, 0, 0, 0};
            fg = hov ? fromRgb(0xFF, 0x7A, 0x7A) : p.error;
            border = focused ? p.error : Color{0, 0, 0, 0};
            borderW = focused ? 1.5f : 0.0f;
        } else {
            bg = hov ? p.error : fromRgb(0x24, 0x12, 0x14);
            border = hov ? p.error : fromRgb(0x6E, 0x28, 0x2A);
            fg = hov ? Color{1, 1, 1, 1} : fromRgb(0xFF, 0x73, 0x73);
            borderW = focused ? 1.5f : 1.0f;
        }

        if (bg.a > 0.001f) r.fillRect(rect, bg.withAlpha(bg.a * alpha), 20.0f);
        if (borderW > 0.0f && border.a > 0.001f) r.strokeRect(rect, border.withAlpha(border.a * alpha), borderW, 20.0f);

        const float textSize = kind == 0 ? 13.5f : 13.0f;
        const bool isBold = (kind == 0 || kind == 1 || kind == 4);
        const float textW = r.measureTextWidth(label, textSize, isBold);
        const float iconSpace = iconKind != 0 ? 21.0f : 0.0f;
        const float totalW = iconSpace + textW;
        const float startX = rect.left + (rect.width() - totalW) * 0.5f;
        const float cy = rect.top + rect.height() * 0.5f;
        const Color fgEff = fg.withAlpha(alpha);
        if (iconKind != 0) {
            const Rect ib{startX, cy - 6.5f, startX + 13.0f, cy + 6.5f};
            if (iconKind == 1) drawFolderVector(dc, ib, fgEff);
            else if (iconKind == 2) drawDownloadVector(dc, ib, fgEff);
            else if (iconKind == 3) drawTrashVector(dc, ib, fgEff);
            else if (iconKind == 4) drawPlayVector(dc, ib, fgEff);
        }
        drawTextCenteredY(r, label, {startX + iconSpace, rect.top, rect.right - 6.0f, rect.bottom},
                          textSize, fgEff, TextAlign::Left, isBold);
    }

    void paintFolderBox(Renderer& r, ID2D1DeviceContext* dc, const SetupPalette& p, const Rect& rect,
                        const std::wstring& path, bool isErr, std::size_t maxChars) {
        r.fillRect(rect, p.bgSunken, 8.0f);
        r.strokeRect(rect, isErr ? p.error : p.hairControl, 1.0f, 8.0f);
        const float cy = rect.top + rect.height() * 0.5f;
        drawFolderVector(dc, {rect.left + 12.0f, cy - 6.5f, rect.left + 27.0f, cy + 6.5f},
                         isErr ? p.error : p.fgTertiary);
        drawTextCenteredY(r, fitPathMiddle(path, maxChars), {rect.left + 37.0f, rect.top, rect.right - 10.0f, rect.bottom},
                          13.0f, p.fgPrimary);
    }

    void paintOptionToggleRow(Renderer& r, const SetupPalette& p, const Rect& row, const std::wstring& title,
                              const std::wstring& desc, double animT, bool focused, bool isLast) {
        if (!isLast) r.fillRect({row.left, row.bottom - 1.0f, row.right, row.bottom}, p.hairSubtle);
        if (isHovered(row) || focused) {
            r.fillRect({row.left - 6.0f, row.top + 2.0f, row.right + 6.0f, row.bottom - 3.0f},
                       p.fgPrimary.withAlpha(focused ? 0.06f : 0.035f), 8.0f);
        }
        const float textRight = row.right - 56.0f;
        if (desc.empty()) {
            drawTextCenteredY(r, title, {row.left, row.top, textRight, row.bottom}, 13.5f, p.fgPrimary, TextAlign::Left,
                              true);
        } else {
            r.drawText(title, {row.left, row.top + 8.0f, textRight, row.top + 28.0f}, 13.5f, p.fgPrimary,
                       TextAlign::Left, true);
            r.drawText(desc, {row.left, row.top + 31.0f, textRight, row.bottom - 4.0f}, 12.0f, p.fgSecondary,
                       TextAlign::Left, false, true);
        }

        const float cy = row.top + row.height() * 0.5f;
        const Rect track{row.right - 40.0f, cy - 11.0f, row.right, cy + 11.0f};
        const float t = static_cast<float>(std::clamp(animT, 0.0, 1.0));
        const Color offTrack = p.isLight ? fromRgb(0xD2, 0xD4, 0xDC) : fromRgb(0x23, 0x23, 0x2A);
        const Color offBorder = p.isLight ? fromRgb(0xB4, 0xB7, 0xC2) : fromRgb(0x3B, 0x3B, 0x45);
        const Color offThumb = p.isLight ? fromRgb(0x6E, 0x71, 0x7D) : fromRgb(0x8E, 0x8E, 0x95);

        r.fillRect(track, lerpColor(offTrack, p.accent, t), 11.0f);
        r.strokeRect(track, focused ? p.accent : lerpColor(offBorder, p.accent, t), focused ? 1.5f : 1.0f, 11.0f);
        const float thumbCx = track.left + 10.0f + t * 18.0f;
        r.fillCircle(thumbCx, cy, 8.0f, lerpColor(offThumb, p.onAccent, t));
    }

    void paintDialVisual(Renderer& r, ID2D1DeviceContext* dc, const SetupPalette& p, float h) {
        if (!dc) return;
        ensureCleanLogo(r);
        const float cx = kLeftPanelW * 0.5f;
        const float cy = std::clamp(318.0f, 200.0f, h - 120.0f);
        const double now = steadySeconds();
        const bool animating = !result.reduceMotion && !snapScreenshot && page != PageKind::Done && page != PageKind::Error;

        // 1. Subtle breathing radial Platinum glow behind the disc
        const float glowPulse = animating ? static_cast<float>(0.08 + 0.025 * std::sin(now * 1.8)) : 0.095f;
        const Color glowTint = dialFailed ? p.error : p.accent;
        {
            D2D1_GRADIENT_STOP stops[2]{
                {0.0f, toD2D(glowTint.withAlpha(glowPulse))},
                {1.0f, toD2D(glowTint.withAlpha(0.0f))},
            };
            ComPtr<ID2D1GradientStopCollection> stopCol;
            ComPtr<ID2D1RadialGradientBrush> radial;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &stopCol)) &&
                SUCCEEDED(dc->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(pt(cx, cy), pt(0.0f, 0.0f), 230.0f, 230.0f),
                    stopCol.Get(), &radial))) {
                dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, kLeftPanelW, h), radial.Get());
            }
        }

        // 2. Two thin concentric rings
        constexpr float kMarkRadius = 56.0f;
        constexpr float kInnerRing = kMarkRadius + 22.0f;
        constexpr float kOuterRing = kMarkRadius + 44.0f;
        constexpr float kTickInner = 112.0f;
        constexpr float kTickOuter = 121.0f;
        constexpr int kTickCount = 72;
        r.strokeCircle(cx, cy, kInnerRing, p.hairSubtle, 1.0f);
        r.strokeCircle(cx, cy, kOuterRing, p.hairSubtle, 1.0f);

        // 3. 72 radial precision ticks
        ComPtr<ID2D1Factory> factory;
        dc->GetFactory(&factory);
        ComPtr<ID2D1StrokeStyle> roundStyle;
        if (factory) {
            const auto props = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
            factory->CreateStrokeStyle(&props, nullptr, 0, &roundStyle);
        }
        const double litTicks = std::clamp(dialShownProgress, 0.0, 1.0) * kTickCount;
        const double idleSweepPos = std::fmod(now * 16.0, static_cast<double>(kTickCount));
        const Color activeTint = dialFailed ? p.error : p.accent;
        ComPtr<ID2D1SolidColorBrush> tickBrush;
        if (SUCCEEDED(dc->CreateSolidColorBrush(toD2D(p.hairDefault), &tickBrush))) {
            for (int i = 0; i < kTickCount; ++i) {
                const double angleRad = (static_cast<double>(i) * (360.0 / kTickCount) - 90.0) * kPi / 180.0;
                const bool major = (i % 6 == 0);
                const float rIn = major ? kTickInner - 4.0f : kTickInner;
                double lit = std::clamp(litTicks - static_cast<double>(i), 0.0, 1.0);
                if (!dialProgressMode && dialTargetBadge < 0.05 && animating && dialTargetProgress <= 0.001) {
                    double dist = std::fabs(static_cast<double>(i) - idleSweepPos);
                    dist = (std::min)(dist, static_cast<double>(kTickCount) - dist);
                    if (dist < 7.0) lit = 0.28 * std::cos((dist / 7.0) * (kPi * 0.5));
                }
                const Color baseCol = major ? p.hairStrong : p.hairDefault;
                const Color tickCol = lerpColor(baseCol, activeTint, static_cast<float>(lit));
                tickBrush->SetColor(toD2D(tickCol));
                const float cA = static_cast<float>(std::cos(angleRad));
                const float sA = static_cast<float>(std::sin(angleRad));
                dc->DrawLine(pt(cx + cA * rIn, cy + sA * rIn), pt(cx + cA * kTickOuter, cy + sA * kTickOuter),
                             tickBrush.Get(), major ? 1.5f : 1.25f, roundStyle.Get());
            }
        }

        // 4. Spinning OmniTune Platinum disc logo clipped to a clean circle
        if (cleanLogoBitmap && factory) {
            ComPtr<ID2D1EllipseGeometry> clipGeo;
            ComPtr<ID2D1Layer> layer;
            if (SUCCEEDED(factory->CreateEllipseGeometry(D2D1::Ellipse(pt(cx, cy), kMarkRadius, kMarkRadius), &clipGeo)) &&
                SUCCEEDED(dc->CreateLayer(&layer))) {
                dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.Get()), layer.Get());
                D2D1_MATRIX_3X2_F prevTransform{};
                dc->GetTransform(&prevTransform);
                dc->SetTransform(D2D1::Matrix3x2F::Rotation(static_cast<float>(dialAngleDeg), pt(cx, cy)) *
                                 prevTransform);
                constexpr float kDrawSize = kMarkRadius * 2.32f;
                dc->DrawBitmap(cleanLogoBitmap.Get(),
                               D2D1::RectF(cx - kDrawSize * 0.5f, cy - kDrawSize * 0.5f,
                                           cx + kDrawSize * 0.5f, cy + kDrawSize * 0.5f),
                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                dc->SetTransform(prevTransform);
                dc->PopLayer();
            }
        } else {
            r.fillCircle(cx, cy, kMarkRadius, p.bgElevated);
        }
        r.strokeCircle(cx, cy, kMarkRadius, fromRgb(0xE8, 0xE8, 0xEB, 46.0f / 255.0f), 1.0f);

        // 5. Done / Error badge
        if (dialShownBadge > 0.01) {
            const float bx = cx + kMarkRadius * 0.72f;
            const float by = cy + kMarkRadius * 0.72f;
            const float rad = 17.0f * static_cast<float>(0.65 + 0.35 * dialShownBadge);
            const float op = static_cast<float>((std::min)(1.0, dialShownBadge * 1.3));
            r.fillCircle(bx, by, rad + 3.0f, p.bgLeft.withAlpha(op));
            r.fillCircle(bx, by, rad, (dialFailed ? p.error : p.accent).withAlpha(op));
            const Color fgBadge = (dialFailed ? Color{1, 1, 1, 1} : p.onAccent).withAlpha(op);
            if (dialFailed) {
                const float s = 5.0f * (rad / 17.0f);
                r.drawLine(bx - s, by - s, bx + s, by + s, fgBadge, 2.2f);
                r.drawLine(bx + s, by - s, bx - s, by + s, fgBadge, 2.2f);
            } else {
                drawCheckVector(dc, bx, by, (rad / 17.0f) * 1.35f, fgBadge, 2.2f);
            }
        }
    }

    void paintWavyBar(ID2D1DeviceContext* dc, const SetupPalette& p, const Rect& bounds) {
        if (!dc || bounds.width() < 8.0f) return;
        const float cy = bounds.top + bounds.height() * 0.5f;
        const float w = bounds.width();
        const float splitX = bounds.left + std::clamp(static_cast<float>(wavyShown), 0.0f, 1.0f) * w;
        const float gap = 4.5f;

        ComPtr<ID2D1Factory> factory;
        dc->GetFactory(&factory);
        ComPtr<ID2D1StrokeStyle> roundStyle;
        if (factory) {
            const auto props = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
            factory->CreateStrokeStyle(&props, nullptr, 0, &roundStyle);
        }
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(dc->CreateSolidColorBrush(toD2D(p.hairStrong), &brush))) return;

        const float restStart = (std::min)(bounds.right, splitX + gap);
        if (restStart < bounds.right) {
            dc->DrawLine(pt(restStart, cy), pt(bounds.right, cy), brush.Get(), 1.75f, roundStyle.Get());
        }

        const float waveEnd = (std::max)(bounds.left, splitX - gap * 0.6f);
        if (waveEnd - bounds.left > 2.0f && factory) {
            const double phase = (!result.reduceMotion && !snapScreenshot) ? steadySeconds() * 4.2 : wavyFrozenPhase;
            constexpr float amp = 2.6f;
            constexpr float freq = 0.24f;
            ComPtr<ID2D1PathGeometry> geo;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
                sink->BeginFigure(pt(bounds.left, cy + static_cast<float>(std::sin(phase) * amp)),
                                  D2D1_FIGURE_BEGIN_HOLLOW);
                for (float lx = 2.0f; bounds.left + lx <= waveEnd; lx += 2.0f) {
                    const float yOff = static_cast<float>(std::sin(lx * freq - phase) * amp);
                    sink->AddLine(pt(bounds.left + lx, cy + yOff));
                }
                const float endLx = waveEnd - bounds.left;
                sink->AddLine(pt(waveEnd, cy + static_cast<float>(std::sin(endLx * freq - phase) * amp)));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                brush->SetColor(toD2D(p.accent));
                dc->DrawGeometry(geo.Get(), brush.Get(), 1.9f, roundStyle.Get());
            }
        }

        brush->SetColor(toD2D(p.accent));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(splitX - 2.0f, cy - 8.0f, splitX + 2.0f, cy + 8.0f),
                                                   2.0f, 2.0f),
                                 brush.Get());
    }

    void paintStepBadge(Renderer& r, ID2D1DeviceContext* dc, const SetupPalette& p, float cx, float cy, StepState st) {
        if (st == StepState::Done) {
            r.fillCircle(cx, cy, 10.0f, p.accent);
            drawCheckVector(dc, cx, cy, 1.0f, p.onAccent, 1.8f);
        } else if (st == StepState::Active) {
            r.strokeCircle(cx, cy, 9.5f, p.hairDefault, 1.5f);
            if (dc) {
                const double startDeg = (!result.reduceMotion && !snapScreenshot)
                                            ? std::fmod(steadySeconds() * 400.0, 360.0)
                                            : 20.0;
                const double sweepDeg = 105.0;
                const double a0 = startDeg * kPi / 180.0;
                const double a1 = (startDeg + sweepDeg) * kPi / 180.0;
                ComPtr<ID2D1Factory> factory;
                dc->GetFactory(&factory);
                ComPtr<ID2D1PathGeometry> geo;
                ComPtr<ID2D1GeometrySink> sink;
                ComPtr<ID2D1StrokeStyle> roundStyle;
                if (factory && SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
                    const auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
                    factory->CreateStrokeStyle(&props, nullptr, 0, &roundStyle);
                    sink->BeginFigure(pt(cx + static_cast<float>(std::cos(a0) * 9.5),
                                         cy + static_cast<float>(std::sin(a0) * 9.5)),
                                      D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(
                        pt(cx + static_cast<float>(std::cos(a1) * 9.5), cy + static_cast<float>(std::sin(a1) * 9.5)),
                        D2D1::SizeF(9.5f, 9.5f), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    ComPtr<ID2D1SolidColorBrush> brush;
                    if (SUCCEEDED(dc->CreateSolidColorBrush(toD2D(p.accent), &brush))) {
                        dc->DrawGeometry(geo.Get(), brush.Get(), 1.8f, roundStyle.Get());
                    }
                }
            }
        } else {
            r.strokeCircle(cx, cy, 9.5f, p.hairDefault, 1.25f);
        }
    }

    void paintHeroTitle(Renderer& r, const SetupPalette& p, const Rect& c,
                        const std::wstring& line1, const std::wstring& line2, float yOffset = 22.0f) {
        r.drawText(line1, {c.left, c.top + yOffset, c.right, c.top + yOffset + 46.0f},
                   38.0f, p.fgPrimary, TextAlign::Left, true);
        if (!line2.empty()) {
            r.drawText(line2, {c.left, c.top + yOffset + 42.0f, c.right, c.top + yOffset + 90.0f},
                       38.0f, p.fgPrimary, TextAlign::Left, false, false, TextFont::Interface, true);
        }
    }

    void paint(Renderer& r) {
        stepAnimations();
        r.setInterfaceFont(L"");
        const SetupPalette p = makePalette(!result.darkTheme);
        ID2D1DeviceContext* dc = r.d2dContext();
        const float w = static_cast<float>(r.width()) / r.dpiScale();
        const float h = static_cast<float>(r.height()) / r.dpiScale();

        // 1. Two-column background
        r.fillRect({0, 0, kLeftPanelW, h}, p.bgLeft);
        r.fillRect({kLeftPanelW, 0, w, h}, p.bgRight);
        r.fillRect({kLeftPanelW - 1.0f, 0, kLeftPanelW, h}, p.leftBorder);

        // 2. Animated Platinum vinyl disc & 72-tick radial dial
        paintDialVisual(r, dc, p, h);

        // 3. Bottom-left metadata
        const std::wstring verText = L"VERSION " + upperWide(ot::core::toWide(input.packageVersion));
        const std::wstring sizeText = L"WINDOWS \u00B7 X64 \u00B7 " + formatSizeMb(input.packageSizeBytes);
        r.drawText(verText, {40.0f, h - 54.0f, kLeftPanelW - 24.0f, h - 38.0f}, 10.5f, p.fgTertiary,
                   TextAlign::Left, false, false, TextFont::Monospace);
        r.drawText(sizeText, {40.0f, h - 36.0f, kLeftPanelW - 24.0f, h - 20.0f}, 10.5f, p.fgTertiary,
                   TextAlign::Left, false, false, TextFont::Monospace);

        // 4. Right panel with page transition slide + fade
        const Rect c = contentRect(w, h);
        const float slideX = static_cast<float>((1.0 - pageAnimT) * 18.0);
        const float pageOp = static_cast<float>(std::clamp(pageAnimT, 0.0, 1.0));
        const bool usingPageLayer = (pageOp < 0.999f || std::fabs(slideX) > 0.1f);
        if (usingPageLayer) {
            r.pushOpacityLayer({kLeftPanelW, 0.0f, w, h}, pageOp);
            r.pushTranslation(slideX, 0.0f);
        }

        if (page == PageKind::Welcome) {
            const bool fresh = !input.alreadyInstalled;
            const std::wstring eyebrow = fresh ? L"WELCOME" : L"INSTALLED";
            const std::wstring h1 = fresh ? L"Your music," : L"OmniTune is";
            const std::wstring h2 = fresh ? L"one click away." : L"already installed.";
            const std::wstring sub = fresh
                ? L"An ad-free, lightweight, native Windows music player. Your Spotify library is here; audio streams from YouTube."
                : L"OmniTune is installed on this PC. Repairing or updating writes the files and shortcuts again; your settings stay.";

            r.drawText(eyebrow, {c.left, c.top, c.right, c.top + 18.0f}, 11.0f, p.accent,
                       TextAlign::Left, true, false, TextFont::Monospace);
            paintHeroTitle(r, p, c, h1, h2);
            r.drawText(sub, {c.left, c.top + 108.0f, c.right, c.top + 152.0f}, 13.5f, p.fgSecondary,
                       TextAlign::Left, false, true);

            r.drawText(L"INSTALL FOLDER", {c.left, c.top + 154.0f, c.right, c.top + 170.0f}, 10.5f,
                       p.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
            const Rect fBox = folderBoxRect(c, fresh, 174.0f);
            paintFolderBox(r, dc, p, fBox, result.installDirectory.wstring(), !dirWritable, fresh ? 28 : 44);
            if (fresh) {
                paintButtonPill(r, dc, p, changeFolderBtnRect(c, 174.0f), L"Change...", 1, focus == 0, true, 1);
            }

            const std::wstring note = !dirWritable
                ? L"This folder requires administrator rights. Pick a user-writable folder."
                : freeBytes >= 0
                    ? formatSizeMb(input.packageSizeBytes) + L" needed \u00B7 " + formatSizeMb(static_cast<uint64_t>(freeBytes)) + L" free \u00B7 no admin rights needed"
                    : formatSizeMb(input.packageSizeBytes) + L" needed \u00B7 no admin rights needed";
            r.drawText(note, {c.left, c.top + 220.0f, c.right, c.top + 244.0f}, 12.0f,
                       !dirWritable ? p.error : p.fgTertiary, TextAlign::Left, false, true);

            paintOptionToggleRow(r, p, optionRowRect(c, 0), tr("Create Start menu shortcut"), L"", switchAnimT[0], focus == 1, false);
            paintOptionToggleRow(r, p, optionRowRect(c, 1), tr("Create desktop shortcut"), L"", switchAnimT[1], focus == 2, false);
            paintOptionToggleRow(r, p, optionRowRect(c, 2), tr("Start OmniTune when I sign in"), L"", switchAnimT[2], focus == 3, false);
            paintOptionToggleRow(r, p, optionRowRect(c, 3), L"Open OmniTune when done", L"", switchAnimT[3], focus == 4, true);

            if (!fresh) {
                paintButtonPill(r, dc, p, welcomeUninstallRect(c), L"Uninstall...", 3, focus == 5, true, 3);
            }
            paintButtonPill(r, dc, p, footerCancelRect(c), tr("Cancel"), 2, focus == cancelFocus(), true, 0);
            paintButtonPill(r, dc, p, footerPrimaryRect(c), fresh ? tr("Install") : L"Repair",
                            0, focus == buttonFocus(), dirWritable, 2);
        } else if (page == PageKind::Uninstall) {
            r.drawText(L"UNINSTALL", {c.left, c.top, c.right, c.top + 18.0f}, 11.0f, p.error,
                       TextAlign::Left, true, false, TextFont::Monospace);
            paintHeroTitle(r, p, c, L"Uninstall", L"OmniTune?");
            r.drawText(L"Application files, shortcuts, and the Windows Apps registration will be removed. Downloaded music tracks are kept.",
                       {c.left, c.top + 108.0f, c.right, c.top + 168.0f}, 13.5f, p.fgSecondary,
                       TextAlign::Left, false, true);
            r.drawText(L"LOCATION", {c.left, c.top + 174.0f, c.right, c.top + 190.0f}, 10.5f,
                       p.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
            paintFolderBox(r, dc, p, folderBoxRect(c, false, 194.0f), result.installDirectory.wstring(), false, 44);
            paintOptionToggleRow(
                r, p, uninstallKeepRowRect(c), L"Keep my settings and library",
                L"Your Spotify session, playlists, preferences, and audio cache stay on this PC for future reinstalls.",
                keepSwitchAnimT, focus == 0, true);
            paintButtonPill(r, dc, p, footerCancelRect(c), tr("Cancel"), 2, focus == cancelFocus(), true, 0);
            paintButtonPill(r, dc, p, footerPrimaryRect(c), tr("Uninstall"), 4, focus == buttonFocus(), true, 3);
        } else if (page == PageKind::Progress) {
            const bool removing = input.uninstall || result.requestedUninstall;
            r.drawText(removing ? L"UNINSTALLING" : L"INSTALLING", {c.left, c.top, c.right, c.top + 18.0f},
                       11.0f, p.accent, TextAlign::Left, true, false, TextFont::Monospace);
            const std::wstring pctNum = std::to_wstring(progress);
            const float numW = r.measureTextWidth(pctNum, 72.0f, true);
            r.drawText(pctNum, {c.left - 3.0f, c.top + 22.0f, c.left + numW + 20.0f, c.top + 104.0f},
                       72.0f, p.fgPrimary, TextAlign::Left, true);
            r.drawText(L"%", {c.left + numW + 2.0f, c.top + 52.0f, c.left + numW + 52.0f, c.top + 100.0f},
                       38.0f, p.fgSecondary, TextAlign::Left, false, false, TextFont::Interface, true);

            paintWavyBar(dc, p, {c.left, c.top + 122.0f, c.right, c.top + 142.0f});

            if (removing) {
                const StepState stRemove = progress >= 100 ? StepState::Done : StepState::Active;
                paintStepBadge(r, dc, p, c.left + 11.0f, c.top + 184.0f, stRemove);
                drawTextCenteredY(r, L"Removing files, shortcuts, and registration",
                                  {c.left + 34.0f, c.top + 166.0f, c.right, c.top + 202.0f}, 14.0f,
                                  stRemove == StepState::Active ? p.fgPrimary : p.fgSecondary,
                                  TextAlign::Left, stRemove == StepState::Active);
            } else {
                const StepState st0 = progress >= 52 ? StepState::Done : StepState::Active;
                const StepState st1 = progress >= 93 ? StepState::Done : (progress >= 52 ? StepState::Active : StepState::Pending);
                const StepState st2 = progress >= 100 ? StepState::Done : (progress >= 93 ? StepState::Active : StepState::Pending);
                const struct { const wchar_t* label; StepState st; } steps[3] = {
                    {L"Verifying the package", st0},
                    {L"Unpacking and placing the files", st1},
                    {L"Shortcuts and Windows registration", st2},
                };
                for (int i = 0; i < 3; ++i) {
                    const float ry = c.top + 166.0f + static_cast<float>(i) * 38.0f;
                    paintStepBadge(r, dc, p, c.left + 11.0f, ry + 18.0f, steps[i].st);
                    const Color col = steps[i].st == StepState::Active ? p.fgPrimary
                                    : steps[i].st == StepState::Done   ? p.fgSecondary : p.fgTertiary;
                    drawTextCenteredY(r, steps[i].label, {c.left + 34.0f, ry, c.right, ry + 36.0f},
                                      14.0f, col, TextAlign::Left, steps[i].st == StepState::Active);
                }
            }

            if (!status.empty()) {
                r.drawText(status, {c.left, c.top + 312.0f, c.right, c.top + 342.0f}, 12.5f, p.fgSecondary,
                           TextAlign::Left, false, true);
            }
            drawTextCenteredY(r, L"This takes a few seconds. Keep this window open.",
                              {c.left, c.bottom - 34.0f, c.right - 108.0f, c.bottom}, 12.0f, p.fgTertiary);
            paintButtonPill(r, dc, p, {c.right - 96.0f, c.bottom - 40.0f, c.right, c.bottom}, tr("Cancel"),
                            2, focus == 0, !cancelRequested, 0);
        } else {
            const bool isErr = (page == PageKind::Error);
            const bool removed = input.uninstall || result.requestedUninstall;
            const std::wstring eyebrow = isErr ? L"FAILED" : L"COMPLETE";
            const std::wstring h1 = isErr ? (removed ? L"Uninstall" : L"Installation")
                                          : (removed ? L"Uninstalled." : L"Ready.");
            const std::wstring h2 = isErr ? L"could not finish."
                                          : (removed ? L"See you soon." : L"Enjoy listening.");
            const std::wstring sub = isErr
                ? ot::core::toWide(result.error.empty() ? "An unexpected error occurred." : result.error)
                : !result.completionMessage.empty()
                    ? result.completionMessage
                    : removed
                        ? (result.removeData ? L"Application files, settings, and cache were removed."
                                             : L"Your settings, Spotify session, and library remain on this PC.")
                        : (L"OmniTune v" + ot::core::toWide(input.packageVersion) + L" (Windows Settings > Apps).");

            r.drawText(eyebrow, {c.left, c.top, c.right, c.top + 18.0f}, 11.0f, isErr ? p.error : p.accent,
                       TextAlign::Left, true, false, TextFont::Monospace);
            paintHeroTitle(r, p, c, h1, h2);
            r.drawText(sub, {c.left, c.top + 108.0f, c.right, c.top + 162.0f}, 13.5f, p.fgSecondary,
                       TextAlign::Left, false, true);

            if (!isErr && !removed) {
                r.drawText(L"INSTALL FOLDER", {c.left, c.top + 168.0f, c.right, c.top + 184.0f}, 10.5f,
                           p.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);
                paintFolderBox(r, dc, p, {c.left, c.top + 188.0f, c.right, c.top + 228.0f},
                               result.installDirectory.wstring(), false, 44);
            }

            if (isErr) {
                paintButtonPill(r, dc, p, footerCancelRect(c), tr("Close"), 2, focus == cancelFocus(), true, 0);
                paintButtonPill(r, dc, p, footerPrimaryRect(c), tr("Retry"), 0, focus == buttonFocus(), true, 0);
            } else if (removed) {
                paintButtonPill(r, dc, p, footerPrimaryRect(c), L"Close", 0, focus == buttonFocus(), true, 0);
            } else {
                paintButtonPill(r, dc, p, footerCancelRect(c), L"Close", 2, focus == cancelFocus(), true, 0);
                paintButtonPill(r, dc, p, footerPrimaryRect(c, 152.0f), L"Open OmniTune",
                                0, focus == buttonFocus(), true, 4);
            }
        }

        if (usingPageLayer) {
            r.popTransform();
            r.popOpacityLayer();
        }

        // 5. Top 40px TitleBar spanning both columns
        if (cleanLogoBitmap && dc) {
            dc->DrawBitmap(cleanLogoBitmap.Get(), D2D1::RectF(14.0f, 9.0f, 36.0f, 31.0f),
                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        drawTextCenteredY(r, L"OmniTune", {44.0f, 0.0f, 130.0f, 40.0f}, 13.5f, p.fgPrimary, TextAlign::Left, true);
        drawTextCenteredY(r, L"SETUP", {118.0f, 1.0f, 180.0f, 40.0f}, 10.5f, p.fgTertiary, TextAlign::Left, false,
                          TextFont::Monospace);

        // Quick accessibility / preview pills in TitleBar (Theme & Motion)
        const Rect tPill = titleThemePillRect(w);
        const Rect mPill = titleMotionPillRect(w);
        r.fillRect(tPill, tPill.contains(hoverX, hoverY) ? p.hairDefault : p.hairSubtle, 11.0f);
        drawTextCenteredY(r, result.darkTheme ? L"Dark" : L"Light", tPill, 10.5f, p.fgSecondary,
                          TextAlign::Center, false, TextFont::Monospace);
        r.fillRect(mPill, mPill.contains(hoverX, hoverY) ? p.hairDefault : p.hairSubtle, 11.0f);
        drawTextCenteredY(r, result.reduceMotion ? L"Static" : L"Anim", mPill, 10.5f,
                          result.reduceMotion ? p.fgTertiary : p.accent, TextAlign::Center, false, TextFont::Monospace);

        const Rect minR = titleMinRect(w);
        const Rect closeR = titleCloseRect(w);
        if (minR.contains(hoverX, hoverY)) r.fillRect(minR, p.hairDefault, 6.0f);
        r.drawLine(minR.left + 15.0f, 20.0f, minR.left + 25.0f, 20.0f,
                   minR.contains(hoverX, hoverY) ? p.fgPrimary : p.fgSecondary, 1.2f);

        const bool closeEnabled = !working;
        const bool closeHov = closeEnabled && closeR.contains(hoverX, hoverY);
        if (closeHov) r.fillRect(closeR, fromRgb(0xC4, 0x2B, 0x1C), 6.0f);
        const Color closeFg = closeHov ? Color{1, 1, 1, 1} : closeEnabled ? p.fgSecondary : p.fgTertiary.withAlpha(0.35f);
        const float cx0 = closeR.left + 15.5f, cy0 = 15.5f;
        r.drawLine(cx0, cy0, cx0 + 9.0f, cy0 + 9.0f, closeFg, 1.25f);
        r.drawLine(cx0 + 9.0f, cy0, cx0, cy0 + 9.0f, closeFg, 1.25f);

        // 6. Remove-Data confirmation modal overlay
        if (confirmingDataRemoval) {
            r.fillRect({0, 0, w, h}, fromRgb(0x05, 0x06, 0x09, 0.72f));
            const Rect dialog{130.0f, 180.0f, w - 130.0f, h - 180.0f};
            r.fillRect(dialog, p.bgElevated, 14.0f);
            r.strokeRect(dialog, p.hairControl, 1.0f, 14.0f);
            r.drawText(tr("Remove saved data too?"), {dialog.left + 28.0f, dialog.top + 26.0f, dialog.right - 28.0f, dialog.top + 62.0f},
                       21.0f, p.fgPrimary, TextAlign::Left, true);
            r.drawText(tr("This permanently deletes settings, cache, history, and downloaded files for this account."),
                       {dialog.left + 28.0f, dialog.top + 72.0f, dialog.right - 28.0f, dialog.top + 132.0f},
                       13.0f, p.fgSecondary, TextAlign::Left, false, true);
            const Rect keep{dialog.left + 28.0f, dialog.bottom - 68.0f, dialog.left + 244.0f, dialog.bottom - 24.0f};
            const Rect remove{dialog.left + 256.0f, dialog.bottom - 68.0f, dialog.right - 28.0f, dialog.bottom - 24.0f};
            paintButtonPill(r, dc, p, keep, tr("Keep my data"), 1, focus == 0, true, 0);
            paintButtonPill(r, dc, p, remove, tr("Remove data"), 4, focus == 1, true, 3);
        }
    }

    int cancelFocus() const {
        if (page == PageKind::Progress) return 0;
        if (page == PageKind::Done || page == PageKind::Error) return 0;
        if (page == PageKind::Uninstall) return 1;
        return input.alreadyInstalled ? 6 : 5;
    }
    int buttonFocus() const {
        if (page == PageKind::Progress) return 0;
        if (page == PageKind::Done || page == PageKind::Error) return 1;
        if (page == PageKind::Uninstall) return 2;
        return input.alreadyInstalled ? 7 : 6;
    }
    int itemCount() const {
        if (confirmingDataRemoval) return 2;
        if (page == PageKind::Progress) return 1;
        if (page == PageKind::Done || page == PageKind::Error) return 2;
        if (page == PageKind::Uninstall) return 3;
        return input.alreadyInstalled ? 8 : 7;
    }

    void chooseDirectory() {
        ComPtr<IFileOpenDialog> dlg;
        if (SUCCEEDED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
            DWORD opts = 0;
            dlg->GetOptions(&opts);
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            const std::wstring title = tr("Choose the OmniTune installation folder");
            dlg->SetTitle(title.c_str());
            if (SUCCEEDED(dlg->Show(window.hwnd()))) {
                ComPtr<IShellItem> item;
                if (SUCCEEDED(dlg->GetResult(&item))) {
                    PWSTR psz = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                        result.installDirectory = psz;
                        ::CoTaskMemFree(psz);
                        syncDirectoryStats();
                        status.clear();
                    }
                }
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return;
        }
        BROWSEINFOW info{};
        const std::wstring title = tr("Choose the OmniTune installation folder");
        info.hwndOwner = window.hwnd();
        info.lpszTitle = title.c_str();
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
        PIDLIST_ABSOLUTE selected = ::SHBrowseForFolderW(&info);
        if (!selected) return;
        wchar_t path[MAX_PATH]{};
        if (::SHGetPathFromIDListW(selected, path)) {
            result.installDirectory = path;
            syncDirectoryStats();
            status.clear();
        }
        ::CoTaskMemFree(selected);
        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
    }

    void pumpWindowMessages() {
        if (!window.hwnd()) return;
        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
        ::UpdateWindow(window.hwnd());
        MSG message{};
        while (::PeekMessageW(&message, window.hwnd(), 0, 0, PM_REMOVE)) {
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }
    }

    void runOperation() {
        if (!operation) {
            result.accepted = true;
            result.operationCompleted = true;
            done = true;
            window.closeNow();
            return;
        }
        switchPage(PageKind::Progress);
        result.accepted = true;
        result.error.clear();
        statusIsError = false;
        cancelRequested = false;
        progress = 0;
        wavyTarget = 0.0;
        const bool removing = input.uninstall || result.requestedUninstall;
        status = removing ? tr("Preparing to uninstall…") : tr("Preparing installation…");
        pumpWindowMessages();

        const SetupProgressFn report = [this](int value, std::wstring_view message) {
            if (cancelRequested) return false;
            progress = std::clamp(value, 0, 100);
            dialTargetProgress = static_cast<double>(progress) / 100.0;
            wavyTarget = dialTargetProgress;
            status.assign(message);
            statusIsError = false;
            pumpWindowMessages();
            return !cancelRequested;
        };
        const SetupCancelFn cancelled = [this] { return cancelRequested; };
        std::string error;
        const bool success = operation(result, report, cancelled, error);
        working = false;
        if (cancelRequested) {
            result.cancelled = true;
            result.error = error.empty() ? "Operation cancelled by user." : error;
            done = true;
            window.closeNow();
            return;
        }
        if (!success) {
            result.error = error.empty() ? "Setup operation failed." : error;
            status = ot::core::toWide(result.error);
            statusIsError = true;
            switchPage(PageKind::Error);
        } else {
            result.operationCompleted = true;
            progress = 100;
            wavyTarget = 1.0;
            status = !result.completionMessage.empty() ? result.completionMessage
                : removing ? tr("OmniTune was removed.") : tr("OmniTune is installed and ready.");
            statusIsError = false;
            if (!removing && result.launchWhenDone) {
                done = true;
                window.closeNow();
                return;
            }
            switchPage(PageKind::Done);
        }
        pumpWindowMessages();
    }

    void confirmRemoveData(bool remove) {
        confirmingDataRemoval = false;
        result.removeData = remove;
        keepSwitchAnimT = remove ? 0.0 : 1.0;
        dataRemovalConfirmed = true;
        runOperation();
    }

    void activate() {
        if (working) {
            cancelRequested = true;
            status = tr("Canceling after the current step…");
            return;
        }
        if (confirmingDataRemoval) {
            confirmRemoveData(focus == 1);
            return;
        }
        if (page == PageKind::Done || page == PageKind::Error) {
            if (focus == cancelFocus()) {
                done = true;
                window.closeNow();
                return;
            }
            if (page == PageKind::Error) {
                switchPage(input.uninstall ? PageKind::Uninstall : PageKind::Welcome);
                return;
            }
            if (!(input.uninstall || result.requestedUninstall) && result.launchWhenDone) {
                const std::filesystem::path exe = result.installDirectory / L"OmniTune.exe";
                std::error_code ec;
                if (std::filesystem::exists(exe, ec) && !ec) {
                    ::ShellExecuteW(nullptr, L"open", exe.c_str(), L"", result.installDirectory.c_str(), SW_SHOWNORMAL);
                }
            }
            done = true;
            window.closeNow();
            return;
        }
        if (focus == cancelFocus()) {
            if (page == PageKind::Uninstall && result.requestedUninstall) {
                result.requestedUninstall = false;
                switchPage(PageKind::Welcome);
                return;
            }
            result.accepted = false;
            done = true;
            window.closeNow();
            return;
        }
        if (focus == buttonFocus()) {
            if ((page == PageKind::Uninstall) && result.removeData && !dataRemovalConfirmed) {
                confirmingDataRemoval = true;
                focus = 0;
                pumpWindowMessages();
            } else {
                if (page == PageKind::Welcome && !dirWritable) return;
                runOperation();
            }
            return;
        }
        if (page == PageKind::Uninstall) {
            if (focus == 0) result.removeData = !result.removeData;
        } else if (page == PageKind::Welcome) {
            if (focus == 0) chooseDirectory();
            else if (focus == 1) result.startMenu = !result.startMenu;
            else if (focus == 2) result.desktop = !result.desktop;
            else if (focus == 3) result.autostart = !result.autostart;
            else if (focus == 4) result.launchWhenDone = !result.launchWhenDone;
            else if (focus == 5 && input.alreadyInstalled) {
                result.requestedUninstall = true;
                switchPage(PageKind::Uninstall);
                return;
            }
        }
        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
    }

    bool inputMessage(UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_TIMER && wp == kAnimTimerId) {
            stepAnimations();
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == WM_CLOSE && working) {
            cancelRequested = true;
            status = tr("Canceling after the current step…");
            return true;
        }
        if (message == WM_CLOSE) {
            if (!result.operationCompleted) result.accepted = false;
            done = true;
            syncAnimTimer();
            window.closeNow();
            return true;
        }
        if (message == WM_KEYDOWN) {
            if (wp == VK_TAB) {
                const int count = itemCount();
                focus = (focus + ((::GetKeyState(VK_SHIFT) & 0x8000) != 0 ? count - 1 : 1)) % count;
                if (working) focus = 0;
                return true;
            }
            if (wp == VK_SPACE || wp == VK_RETURN) {
                activate();
                return true;
            }
            if (wp == VK_ESCAPE) {
                if (working) {
                    cancelRequested = true;
                    status = tr("Canceling after the current step…");
                    return true;
                }
                if (confirmingDataRemoval) {
                    confirmingDataRemoval = false;
                    focus = cancelFocus();
                    return true;
                }
                if (page == PageKind::Uninstall && result.requestedUninstall) {
                    result.requestedUninstall = false;
                    switchPage(PageKind::Welcome);
                    return true;
                }
                if (result.operationCompleted) {
                    done = true;
                    syncAnimTimer();
                    window.closeNow();
                    return true;
                }
                result.accepted = false;
                done = true;
                syncAnimTimer();
                window.closeNow();
                return true;
            }
        }
        if (message == WM_MOUSEMOVE) {
            const float dpi = window.renderer().dpiScale();
            hoverX = static_cast<float>(GET_X_LPARAM(lp)) / dpi;
            hoverY = static_cast<float>(GET_Y_LPARAM(lp)) / dpi;
            return true;
        }
        if (message == WM_LBUTTONDOWN) {
            const float dpi = window.renderer().dpiScale();
            hoverX = pressedX = static_cast<float>(GET_X_LPARAM(lp)) / dpi;
            hoverY = pressedY = static_cast<float>(GET_Y_LPARAM(lp)) / dpi;
            pointerDown = true;
            return true;
        }
        if (message == WM_LBUTTONUP) {
            const float dpi = window.renderer().dpiScale();
            const float x = static_cast<float>(GET_X_LPARAM(lp)) / dpi;
            const float y = static_cast<float>(GET_Y_LPARAM(lp)) / dpi;
            hoverX = x;
            hoverY = y;
            pointerDown = false;
            const float w = static_cast<float>(window.renderer().width()) / dpi;
            const float h = static_cast<float>(window.renderer().height()) / dpi;
            const Rect c = contentRect(w, h);

            if (titleMinRect(w).contains(x, y)) {
                ::ShowWindow(window.hwnd(), SW_MINIMIZE);
                return true;
            }
            if (!working && titleCloseRect(w).contains(x, y)) {
                if (!result.operationCompleted) result.accepted = false;
                done = true;
                syncAnimTimer();
                window.closeNow();
                return true;
            }
            if (titleThemePillRect(w).contains(x, y)) {
                result.darkTheme = !result.darkTheme;
                applyDwmWindowTheme();
                return true;
            }
            if (titleMotionPillRect(w).contains(x, y)) {
                result.reduceMotion = !result.reduceMotion;
                syncAnimTimer();
                return true;
            }

            if (confirmingDataRemoval) {
                const Rect dialog{130.0f, 180.0f, w - 130.0f, h - 180.0f};
                const Rect keep{dialog.left + 28.0f, dialog.bottom - 68.0f, dialog.left + 244.0f, dialog.bottom - 24.0f};
                const Rect remove{dialog.left + 256.0f, dialog.bottom - 68.0f, dialog.right - 28.0f, dialog.bottom - 24.0f};
                if (keep.contains(x, y)) { focus = 0; confirmRemoveData(false); }
                else if (remove.contains(x, y)) { focus = 1; confirmRemoveData(true); }
                return true;
            }
            if (page == PageKind::Progress) {
                const Rect cancelBtn{c.right - 96.0f, c.bottom - 40.0f, c.right, c.bottom};
                if (cancelBtn.contains(x, y)) {
                    cancelRequested = true;
                    status = tr("Canceling after the current step…");
                }
                return true;
            }
            if (page == PageKind::Done || page == PageKind::Error) {
                const bool isErr = (page == PageKind::Error);
                const bool removed = input.uninstall || result.requestedUninstall;
                if (!isErr && !removed) {
                    if (footerCancelRect(c).contains(x, y)) { focus = cancelFocus(); activate(); return true; }
                    if (footerPrimaryRect(c, 152.0f).contains(x, y)) { focus = buttonFocus(); activate(); return true; }
                } else {
                    if (isErr && footerCancelRect(c).contains(x, y)) { focus = cancelFocus(); activate(); return true; }
                    if (footerPrimaryRect(c).contains(x, y)) { focus = buttonFocus(); activate(); return true; }
                }
                return true;
            }
            if (footerCancelRect(c).contains(x, y)) {
                focus = cancelFocus();
                activate();
                return true;
            }
            if (footerPrimaryRect(c).contains(x, y)) {
                focus = buttonFocus();
                activate();
                return true;
            }
            if (page == PageKind::Uninstall) {
                if (uninstallKeepRowRect(c).contains(x, y)) {
                    focus = 0;
                    result.removeData = !result.removeData;
                }
            } else {
                const bool fresh = !input.alreadyInstalled;
                if (fresh && changeFolderBtnRect(c).contains(x, y)) {
                    focus = 0;
                    chooseDirectory();
                } else if (optionRowRect(c, 0).contains(x, y)) {
                    focus = 1;
                    result.startMenu = !result.startMenu;
                } else if (optionRowRect(c, 1).contains(x, y)) {
                    focus = 2;
                    result.desktop = !result.desktop;
                } else if (optionRowRect(c, 2).contains(x, y)) {
                    focus = 3;
                    result.autostart = !result.autostart;
                } else if (optionRowRect(c, 3).contains(x, y)) {
                    focus = 4;
                    result.launchWhenDone = !result.launchWhenDone;
                } else if (!fresh && welcomeUninstallRect(c).contains(x, y)) {
                    focus = 5;
                    activate();
                }
            }
            return true;
        }
        return false;
    }
};

struct Notice {
    Window window;
    std::wstring title;
    std::wstring message;
    bool error = false;
    SetupPalette p = makePalette(systemUsesLightTheme());
    bool closed = false;

    bool onInput(UINT messageId, WPARAM wp, LPARAM) {
        if (messageId == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
            closed = true; window.closeNow(); return true;
        }
        if (messageId == WM_LBUTTONUP) { closed = true; window.closeNow(); return true; }
        return false;
    }
    void paint(Renderer& r) {
        const float w = static_cast<float>(r.width()) / r.dpiScale();
        const float h = static_cast<float>(r.height()) / r.dpiScale();
        r.fillRect({0, 0, w, h}, p.bgRight);
        r.drawText(title, {32, 28, w - 32, 70}, 22, p.fgPrimary, TextAlign::Left, true);
        r.drawText(message, {32, 82, w - 32, h - 74}, 14,
                   error ? p.error : p.fgSecondary, TextAlign::Left, false, true);
        const Rect button{w - 138, h - 62, w - 32, h - 22};
        r.fillRect(button, p.accent, 20.0f);
        drawTextCenteredY(r, tr("Close"), button, 13.5f, p.onAccent, TextAlign::Center, true);
    }
};

} // namespace

SetupWizardResult runSetupWizard(const SetupWizardOptions& options, SetupOperationFn operation) {
    auto wizard = std::make_shared<Wizard>(options, std::move(operation));
    ot::gfx::WindowOptions windowOptions;
    windowOptions.resizable = false;
    windowOptions.closeOnEscape = true;
    windowOptions.scaleInitialSizeForDpi = true;
    windowOptions.dragRegionHeight = 40;
    windowOptions.captionControlsWidth = 186;
    windowOptions.minimumClientWidthDip = 800;
    windowOptions.minimumClientHeightDip = 620;
    if (!wizard->window.create(L"OmniTune Setup", 800, 620, windowOptions)) {
        wizard->result.error = "Setup wizard window initialization failed.";
        return wizard->result;
    }
    wizard->applyDwmWindowTheme();
    wizard->window.setPaint([wizard](Renderer& renderer) { wizard->paint(renderer); });
    wizard->window.setInput([wizard](UINT message, WPARAM wp, LPARAM lp) { return wizard->inputMessage(message, wp, lp); });

    if (!options.screenshotDirectory.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(options.screenshotDirectory, ec);
        if (ec) return wizard->result;
        wizard->snapScreenshot = true;
        wizard->dialAngleDeg = 28.0;
        if (options.uninstall && options.removeData) {
            wizard->switchPage(PageKind::Uninstall, false);
            wizard->confirmingDataRemoval = true;
            wizard->focus = 0;
        }
        const auto name = options.uninstall
            ? options.removeData ? L"setup-uninstall-confirm.png" : L"setup-uninstall.png"
            : L"setup-install.png";
        wizard->result.screenshotCaptured = wizard->window.paintOnce(true, options.screenshotDirectory / name);
        if (!options.uninstall) {
            wizard->switchPage(PageKind::Progress, false);
            wizard->progress = 54;
            wizard->dialTargetProgress = wizard->dialShownProgress = 0.54;
            wizard->wavyTarget = wizard->wavyShown = 0.54;
            wizard->status = tr("Installing application files…");
            wizard->result.screenshotCaptured = wizard->window.paintOnce(
                true, options.screenshotDirectory / L"setup-progress.png") && wizard->result.screenshotCaptured;
        }
        return wizard->result;
    }

    wizard->syncAnimTimer();
    wizard->window.show();
    wizard->window.run();
    return wizard->result;
}

void showSetupNotice(std::string title, std::string message, bool error) {
    auto notice = std::make_shared<Notice>();
    notice->title = ot::core::toWide(title);
    notice->message = ot::core::toWide(message);
    notice->error = error;
    ot::gfx::WindowOptions options;
    options.resizable = false;
    options.closeOnEscape = true;
    options.scaleInitialSizeForDpi = true;
    options.dragRegionHeight = 40;
    if (!notice->window.create(L"OmniTune Setup", 480, 220, options)) return;
    notice->window.setPaint([notice](Renderer& renderer) { notice->paint(renderer); });
    notice->window.setInput([notice](UINT messageId, WPARAM wp, LPARAM lp) { return notice->onInput(messageId, wp, lp); });
    notice->window.show();
    notice->window.run();
}

} // namespace ot::setup

#include "setup/SetupWizard.h"

#include "core/I18n.h"
#include "core/Util.h"
#include "gfx/Theme.h"
#include "gfx/Window.h"

#include <windows.h>
#include <shlobj.h>
#include <windowsx.h>

#include <array>
#include <algorithm>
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

using ot::gfx::Color;
using ot::gfx::Rect;
using ot::gfx::Renderer;
using ot::gfx::Theme;
using ot::gfx::Window;

std::wstring tr(std::string_view key) { return setupText(key); }

struct Wizard {
    SetupWizardOptions input;
    SetupOperationFn operation;
    SetupWizardResult result;
    Window window;
    bool done = false;
    bool working = false;
    bool confirmingDataRemoval = false;
    bool dataRemovalConfirmed = false;
    bool statusIsError = false;
    bool cancelRequested = false;
    int focus = 0;
    int progress = 0;
    std::wstring status;

    Wizard(SetupWizardOptions value, SetupOperationFn action) : input(std::move(value)), operation(std::move(action)) {
        result.installDirectory = input.installDirectory;
        result.startMenu = input.startMenu;
        result.desktop = input.desktop;
        result.autostart = input.autostart;
        result.removeData = input.removeData;
    }

    Theme theme() const { return Theme::loadEmbedded(!result.darkTheme); }

    void paint(Renderer& r) {
        const Theme t = theme();
        const float w = static_cast<float>(r.width());
        const float h = static_cast<float>(r.height());
        r.fillRect({0, 0, w, h}, t.bgBase);
        r.fillCircle(w - 68.0f, 52.0f, 96.0f, t.accent.withAlpha(0.055f));
        r.drawText(L"OMNITUNE", {54, 24, w - 54, 52}, 13, t.accent, ot::gfx::TextAlign::Left, true);
        r.drawText(input.uninstall ? tr("Uninstall OmniTune") : tr("Install OmniTune"),
                   {54, 66, w - 54, 112}, 31, t.fgPrimary, ot::gfx::TextAlign::Left, true);
        r.drawText(input.uninstall
                       ? tr("Choose whether to keep your saved settings and music data.")
                       : tr("Install the native Windows app for your account."),
                   {56, 116, w - 56, 151}, 14, t.fgSecondary);

        r.fillRect({46, 168, w - 46, h - 94}, t.bgRaised, 14);
        r.strokeRect({46, 168, w - 46, h - 94}, t.hairlineDefault, 1, 14);

        if (!input.uninstall) {
            r.drawText(tr("Install location"), {70, 188, w - 70, 215}, 13, t.fgSecondary, ot::gfx::TextAlign::Left, true);
            const Rect pathRect{68, 220, w - 176, 264};
            r.fillRect(pathRect, t.bgSunken, 8);
            r.strokeRect(pathRect, focus == 0 ? t.accent : t.hairlineDefault, focus == 0 ? 1.5f : 1, 8);
            std::wstring shownPath = result.installDirectory.wstring();
            if (shownPath.size() > 64) shownPath = L"…" + shownPath.substr(shownPath.size() - 61);
            r.drawText(shownPath, {pathRect.left + 14, pathRect.top + 9, pathRect.right - 12, pathRect.bottom - 8},
                       13, t.fgPrimary);
            const Rect browse{w - 164, 220, w - 68, 264};
            r.fillRect(browse, t.bgElevated, 8);
            r.strokeRect(browse, focus == 0 ? t.accent : t.hairlineDefault, 1, 8);
            r.drawText(tr("Browse"), browse, 13, t.fgPrimary, ot::gfx::TextAlign::Center, true);
            drawCheck(r, t, {70, 288, w - 70, 322}, tr("Create Start menu shortcut"), result.startMenu, focus == 1);
            drawCheck(r, t, {70, 332, w - 70, 366}, tr("Create desktop shortcut"), result.desktop, focus == 2);
            drawCheck(r, t, {70, 376, w - 70, 410}, tr("Start OmniTune when I sign in"), result.autostart, focus == 3);
        } else {
            r.drawText(result.installDirectory.wstring(), {70, 194, w - 70, 226}, 14, t.fgPrimary, ot::gfx::TextAlign::Left, true);
            r.drawText(tr("Your account data is kept unless you choose to remove it."),
                       {70, 239, w - 70, 273}, 13, t.fgSecondary);
            drawCheck(r, t, {70, 292, w - 70, 334}, tr("Also remove saved settings and data"), result.removeData, focus == 0);
            r.drawText(tr("This action cannot be undone."), {94, 335, w - 70, 360}, 12,
                       result.removeData ? Color{0.95f, 0.42f, 0.38f, 1} : t.fgTertiary);
        }

        const float prefsY = input.uninstall ? 374.0f : 424.0f;
        drawCheck(r, t, {70, prefsY, 300, prefsY + 32}, tr("Light theme"), !result.darkTheme,
                  focus == (input.uninstall ? 1 : 4));
        drawCheck(r, t, {312, prefsY, 550, prefsY + 32}, tr("Reduce motion"), result.reduceMotion,
                  focus == (input.uninstall ? 2 : 5));

        if (!status.empty()) {
            r.drawText(status, {70, h - 84, w - 70, h - 60}, 12,
                       statusIsError ? Color{0.94f, 0.40f, 0.36f, 1} : t.fgSecondary,
                       ot::gfx::TextAlign::Left, false, true);
        }

        if (working || result.operationCompleted) {
            const Rect rail{70, h - 111, w - 70, h - 103};
            r.fillRect(rail, t.hairlineSubtle, 4);
            if (progress > 0) r.fillRect({rail.left, rail.top, rail.left + rail.width() * progress / 100.0f,
                                          rail.bottom}, t.accent, 4);
        }

        const Rect cancel{w - 270, h - 62, w - 164, h - 22};
        const Rect accept{w - 152, h - 62, w - 46, h - 22};
        r.fillRect(cancel, t.bgElevated, 9);
        const std::wstring cancelLabel = working ? tr("Cancel") : result.operationCompleted ? tr("Close") : tr("Cancel");
        r.strokeRect(cancel, focus == cancelFocus() ? t.accent : t.hairlineDefault,
                     focus == cancelFocus() ? 1.5f : 1.0f, 9);
        r.drawText(cancelLabel, cancel, 13, t.fgPrimary, ot::gfx::TextAlign::Center, true);
        r.fillRect(accept, working ? t.bgElevated : t.accent, 9);
        r.strokeRect(accept, !working && focus == buttonFocus() ? t.onAccent.withAlpha(0.8f) : t.accent,
                     !working && focus == buttonFocus() ? 1.5f : 1.0f, 9);
        const std::wstring actionLabel = working ? tr("Working") : result.operationCompleted ? tr("Done") :
            statusIsError ? tr("Retry") : input.uninstall ? tr("Uninstall") : tr("Install");
        r.drawText(actionLabel, accept, 13, working ? t.fgTertiary : t.onAccent,
                   ot::gfx::TextAlign::Center, true);

        if (confirmingDataRemoval) {
            r.fillRect({0, 0, w, h}, Color{0.02f, 0.03f, 0.05f, 0.68f});
            const Rect dialog{92, 144, w - 92, 416};
            r.fillRect(dialog, t.bgElevated, 14);
            r.strokeRect(dialog, t.hairlineDefault, 1, 14);
            r.drawText(tr("Remove saved data too?"), {124, 174, w - 124, 212}, 22,
                       t.fgPrimary, ot::gfx::TextAlign::Left, true);
            r.drawText(tr("This permanently deletes settings, cache, history, and downloaded files for this account."),
                       {124, 224, w - 124, 280}, 13, t.fgSecondary, ot::gfx::TextAlign::Left, false, true);
            const Rect keep{124, 328, 344, 374};
            const Rect remove{356, 328, w - 124, 374};
            r.fillRect(keep, t.bgRaised, 8);
            r.strokeRect(keep, focus == 0 ? t.accent : t.hairlineDefault, focus == 0 ? 1.5f : 1, 8);
            r.drawText(tr("Keep my data"), keep, 13, t.fgPrimary, ot::gfx::TextAlign::Center, true);
            r.fillRect(remove, Color{0.68f, 0.19f, 0.18f, 1}, 8);
            r.strokeRect(remove, focus == 1 ? t.fgPrimary : Color{0.68f, 0.19f, 0.18f, 1},
                         focus == 1 ? 1.5f : 1, 8);
            r.drawText(tr("Remove data"), remove, 13, Color{1, 1, 1, 1}, ot::gfx::TextAlign::Center, true);
        }
    }

    int cancelFocus() const {
        if (working || result.operationCompleted) return 0;
        return input.uninstall ? 3 : 6;
    }
    int buttonFocus() const {
        if (working || result.operationCompleted) return 1;
        return input.uninstall ? 4 : 7;
    }

    void drawCheck(Renderer& r, const Theme& t, Rect bounds, std::wstring label, bool checked, bool focused) {
        const Rect box{bounds.left, bounds.top + 7, bounds.left + 18, bounds.top + 25};
        r.fillRect(box, checked ? t.accent : t.bgSunken, 4);
        r.strokeRect(box, focused ? t.accent : (checked ? t.accent : t.hairlineDefault), focused ? 2.0f : 1.0f, 4);
        if (checked) r.drawText(L"✓", box, 12, t.onAccent, ot::gfx::TextAlign::Center, true);
        r.drawText(label, {bounds.left + 30, bounds.top + 3, bounds.right, bounds.bottom}, 13, t.fgPrimary);
    }

    void chooseDirectory() {
        BROWSEINFOW info{};
        const std::wstring title = tr("Choose the OmniTune installation folder");
        info.lpszTitle = title.c_str();
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
        PIDLIST_ABSOLUTE selected = ::SHBrowseForFolderW(&info);
        if (!selected) return;
        wchar_t path[MAX_PATH]{};
        if (::SHGetPathFromIDListW(selected, path)) result.installDirectory = path;
        ::CoTaskMemFree(selected);
        status.clear();
        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
    }

    int itemCount() const {
        if (confirmingDataRemoval) return 2;
        if (working || result.operationCompleted) return 2;
        return input.uninstall ? 5 : 8;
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
        working = true;
        result.accepted = true;
        focus = 0;
        result.error.clear();
        statusIsError = false;
        cancelRequested = false;
        progress = 0;
        status = input.uninstall ? tr("Preparing to uninstall…") : tr("Preparing installation…");
        pumpWindowMessages();
        const SetupProgressFn report = [this](int value, std::wstring_view message) {
            if (cancelRequested) return false;
            progress = std::clamp(value, 0, 100);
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
            focus = cancelFocus();
        } else {
            result.operationCompleted = true;
            progress = 100;
            status = !result.completionMessage.empty() ? result.completionMessage
                : input.uninstall ? tr("OmniTune was removed.") : tr("OmniTune is installed and ready.");
            statusIsError = false;
            focus = buttonFocus();
        }
        pumpWindowMessages();
    }

    void confirmRemoveData(bool remove) {
        confirmingDataRemoval = false;
        result.removeData = remove;
        dataRemovalConfirmed = true;
        runOperation();
    }

    void activate() {
        if (working) return;
        if (confirmingDataRemoval) {
            confirmRemoveData(focus == 1);
            return;
        }
        if (focus == cancelFocus()) {
            result.accepted = false;
            done = true;
            window.closeNow();
            return;
        }
        if (focus == buttonFocus()) {
            if (result.operationCompleted) {
                done = true;
                window.closeNow();
            } else if (input.uninstall && result.removeData && !dataRemovalConfirmed) {
                confirmingDataRemoval = true;
                focus = 0;
                pumpWindowMessages();
            } else {
                runOperation();
            }
            return;
        }
        if (input.uninstall) {
            if (focus == 0) result.removeData = !result.removeData;
            else if (focus == 1) result.darkTheme = !result.darkTheme;
                else if (focus == 2) result.reduceMotion = !result.reduceMotion;
        } else {
            if (focus == 0) chooseDirectory();
            else if (focus == 1) result.startMenu = !result.startMenu;
            else if (focus == 2) result.desktop = !result.desktop;
            else if (focus == 3) result.autostart = !result.autostart;
            else if (focus == 4) result.darkTheme = !result.darkTheme;
            else if (focus == 5) result.reduceMotion = !result.reduceMotion;
        }
        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
    }

    bool inputMessage(UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_CLOSE && working) {
            cancelRequested = true;
            status = tr("Canceling after the current step…");
            return true;
        }
        if (message == WM_CLOSE) {
            if (!result.operationCompleted) result.accepted = false;
            done = true;
            window.closeNow();
            return true;
        }
        if (message == WM_KEYDOWN) {
            if (wp == VK_TAB) {
                const int count = itemCount();
                focus = (focus + ((::GetKeyState(VK_SHIFT) & 0x8000) != 0 ? count - 1 : 1)) % count;
                if (working && focus != 0) focus = 0;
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
                if (result.operationCompleted) {
                    done = true;
                    window.closeNow();
                    return true;
                }
                result.accepted = false;
                done = true;
                window.closeNow();
                return true;
            }
        }
        if (message == WM_LBUTTONUP) {
            const float x = static_cast<float>(GET_X_LPARAM(lp));
            const float y = static_cast<float>(GET_Y_LPARAM(lp));
            const float w = static_cast<float>(window.renderer().width());
            const float h = static_cast<float>(window.renderer().height());
            if (confirmingDataRemoval) {
                if (y >= 320 && y < 382 && x >= 112 && x < 350) { focus = 0; confirmRemoveData(false); }
                else if (y >= 320 && y < 382 && x >= 350 && x < w - 112) { focus = 1; confirmRemoveData(true); }
                return true;
            }
            if (working) {
                if (y >= h - 64 && x >= w - 280 && x < w - 160) {
                    cancelRequested = true;
                    status = tr("Canceling after the current step…");
                }
                return true;
            }
            if (y >= h - 64 && x >= w - 280 && x < w - 160) {
                if (result.operationCompleted) { done = true; window.closeNow(); }
                else { focus = cancelFocus(); result.accepted = false; done = true; window.closeNow(); }
                return true;
            }
            if (y >= h - 64 && x >= w - 156) {
                focus = buttonFocus();
                activate();
                return true;
            }
            if (input.uninstall) {
                if (y >= 286 && y < 342) { focus = 0; result.removeData = !result.removeData; }
                else if (y >= 366 && y < 414 && x < 300) { focus = 1; result.darkTheme = !result.darkTheme; }
                else if (y >= 366 && y < 414) { focus = 2; result.reduceMotion = !result.reduceMotion; }
            } else {
                if (y >= 218 && y < 266 && x >= w - 170) { focus = 0; chooseDirectory(); }
                else if (y >= 286 && y < 322) { focus = 1; result.startMenu = !result.startMenu; }
                else if (y >= 330 && y < 370) { focus = 2; result.desktop = !result.desktop; }
                else if (y >= 374 && y < 414) { focus = 3; result.autostart = !result.autostart; }
                else if (y >= 420 && y < 462 && x < 300) { focus = 4; result.darkTheme = !result.darkTheme; }
                else if (y >= 420 && y < 462) { focus = 5; result.reduceMotion = !result.reduceMotion; }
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
    Theme theme = Theme::loadEmbedded(false);
    bool closed = false;

    bool onInput(UINT messageId, WPARAM wp, LPARAM) {
        if (messageId == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
            closed = true; window.closeNow(); return true;
        }
        if (messageId == WM_LBUTTONUP) { closed = true; window.closeNow(); return true; }
        return false;
    }
    void paint(Renderer& r) {
        r.fillRect({0, 0, static_cast<float>(r.width()), static_cast<float>(r.height())}, theme.bgBase);
        r.drawText(title, {32, 28, static_cast<float>(r.width() - 32), 70}, 22, theme.fgPrimary,
                   ot::gfx::TextAlign::Left, true);
        r.drawText(message, {32, 88, static_cast<float>(r.width() - 32), 160}, 14,
                   error ? Color{0.95f, 0.42f, 0.38f, 1} : theme.fgSecondary,
                   ot::gfx::TextAlign::Left, false, true);
        const Rect button{static_cast<float>(r.width() - 138), static_cast<float>(r.height() - 62),
                          static_cast<float>(r.width() - 32), static_cast<float>(r.height() - 22)};
        r.fillRect(button, theme.accent, 9);
        r.drawText(tr("Close"), button, 13, theme.onAccent, ot::gfx::TextAlign::Center, true);
    }
};

} // namespace

SetupWizardResult runSetupWizard(const SetupWizardOptions& options, SetupOperationFn operation) {
    auto wizard = std::make_shared<Wizard>(options, std::move(operation));
    ot::gfx::WindowOptions windowOptions;
    windowOptions.resizable = false;
    windowOptions.closeOnEscape = true;
    windowOptions.dragRegionHeight = 52;
    windowOptions.minimumClientWidthDip = 760;
    windowOptions.minimumClientHeightDip = 560;
    if (!wizard->window.create(L"OmniTune Setup", 760, 560, windowOptions)) {
        wizard->result.error = "Setup wizard window initialization failed.";
        return wizard->result;
    }
    wizard->window.setPaint([wizard](Renderer& renderer) { wizard->paint(renderer); });
    wizard->window.setInput([wizard](UINT message, WPARAM wp, LPARAM lp) { return wizard->inputMessage(message, wp, lp); });

    if (!options.screenshotDirectory.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(options.screenshotDirectory, ec);
        if (ec) return wizard->result;
        if (options.uninstall && options.removeData) {
            wizard->confirmingDataRemoval = true;
            wizard->focus = 0;
        }
        const auto name = options.uninstall
            ? options.removeData ? L"setup-uninstall-confirm.png" : L"setup-uninstall.png"
            : L"setup-install.png";
        wizard->result.screenshotCaptured = wizard->window.paintOnce(true, options.screenshotDirectory / name);
        if (!options.uninstall) {
            wizard->working = true;
            wizard->progress = 54;
            wizard->focus = 0;
            wizard->status = tr("Installing application files…");
            wizard->result.screenshotCaptured = wizard->window.paintOnce(
                true, options.screenshotDirectory / L"setup-progress.png") && wizard->result.screenshotCaptured;
        }
        return wizard->result;
    }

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
    options.dragRegionHeight = 48;
    if (!notice->window.create(L"OmniTune Setup", 480, 220, options)) return;
    notice->window.setPaint([notice](Renderer& renderer) { notice->paint(renderer); });
    notice->window.setInput([notice](UINT messageId, WPARAM wp, LPARAM lp) { return notice->onInput(messageId, wp, lp); });
    notice->window.show();
    notice->window.run();
}

} // namespace ot::setup

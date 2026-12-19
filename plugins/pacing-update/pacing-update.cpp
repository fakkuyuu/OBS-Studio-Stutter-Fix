// SPDX-License-Identifier: GPL-2.0-or-later
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QSaveFile>
#include <QProcessEnvironment>
#include <windows.h>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QStatusBar>
#include <cstring>
#include <QUuid>
#include <QLocale>

OBS_DECLARE_MODULE()

namespace {
QString root;
QPointer<QMainWindow> window;
QPointer<QObject> lifetime;
QPointer<QAction> checkAction, undoAction, autoAction;
bool busy = false;
int current = 0;
using PrerollControl = int (*)(int);
PrerollControl preroll = nullptr;
QPointer<QTimer> preparingTimer;
const QString title = QStringLiteral("Pacing Update");

QString trP(const char *ja, const char *en)
{
	return QString::fromUtf8(QLocale::system().language() == QLocale::Japanese ? ja : en);
}

bool active()
{
	return obs_frontend_recording_active() || obs_frontend_streaming_active() ||
	       obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active();
}

void tell(const QString &message)
{
	if (!window || !lifetime)
		return;
	QMessageBox box(QMessageBox::Information, title, message, QMessageBox::Ok, window);
	box.setTextFormat(Qt::PlainText);
	box.exec();
}

bool confirm(const QString &message)
{
	if (!window || !lifetime)
		return false;
	QMessageBox box(QMessageBox::Question, title, message, QMessageBox::Yes | QMessageBox::No, window);
	box.setTextFormat(Qt::PlainText);
	box.setDefaultButton(QMessageBox::No);
	return box.exec() == QMessageBox::Yes && window && lifetime;
}

void available()
{
	busy = false;
	if (checkAction)
		checkAction->setEnabled(true);
	if (undoAction)
		undoAction->setEnabled(true);
}

void finishUpdate(const QString &operation, const QString &digest)
{
	if (!window || !lifetime)
		return;
	if (active()) {
		tell(trP("配信、録画、リプレイバッファ、仮想カメラを停止してから再試行してください。",
			 "Stop streaming, recording, replay buffer and virtual camera before updating."));
		available();
		return;
	}

	// The helper runs from a private copy, so that it can replace itself too.
	const QString state = root + "/pacing-state";
	const QString runner = state + "/apply-" + QUuid::createUuid().toString(QUuid::Id128) + ".exe";
	const QStringList args{operation, QString::number(QCoreApplication::applicationPid()), digest};
	if (!QDir().mkpath(state) || !QFile::copy(root + "/PacingUpdate.exe", runner) ||
	    !QProcess::startDetached(runner, args, root)) {
		QFile::remove(runner);
		tell(trP("更新ツールを起動できません。フォルダーの書き込み権限を確認してください。",
			 "Could not start the updater. Check folder permissions."));
		available();
		return;
	}
	// The helper waits for both this consent marker and process exit. Never force-quit OBS.
	if (window->close()) {
		QFile marker(runner + ".approved");
		if (marker.open(QIODevice::WriteOnly | QIODevice::NewOnly))
			marker.write("ok");
		else
			blog(LOG_WARNING, "[Pacing] Could not save update approval");
	} else {
		available();
	}
}

void query(bool manual, int download = 0)
{
	if (!lifetime || !window || !checkAction || !undoAction || (!download && busy))
		return;
	if (!manual && (!autoAction || !autoAction->isChecked() || active() || !window->isVisible()))
		return;
	busy = true;
	checkAction->setEnabled(false);
	undoAction->setEnabled(false);
	const auto normal = checkAction->text();
	checkAction->setText(download ? trP("差分を取得中…", "Downloading update…")
				      : trP("更新を確認中…", "Checking for updates…"));
	auto *job = new QProcess(lifetime);
	job->setWorkingDirectory(root);
	auto fail = [job, manual, normal](QString message) {
		blog(LOG_WARNING, "[Pacing] %s", message.toUtf8().constData());
		if (checkAction)
			checkAction->setText(normal);
		job->deleteLater();
		available();
		if (manual)
			tell(message);
	};
	QObject::connect(job, &QProcess::errorOccurred, lifetime.data(), [fail](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart)
			fail(trP("PacingUpdate.exe を起動できません。", "Could not launch PacingUpdate.exe."));
	});
	QObject::connect(job, &QProcess::finished, lifetime.data(), [job, manual, download, normal, fail](int code, QProcess::ExitStatus status) {
		const QJsonObject info = QJsonDocument::fromJson(job->readAllStandardOutput()).object();
		const int build = info.value("build").toInt();
		if (code || status != QProcess::NormalExit || build <= 0 || (download && build != download)) {
			fail(trP("更新に失敗しました。現在のファイルは変更していません。\n", "Update check failed. No changes were made.\n") +
			     info.value("error").toString().left(400));
			return;
		}
		job->deleteLater();
		if (!window || !checkAction)
			return;
		checkAction->setText(normal);
		if (download) {
			finishUpdate("apply", info.value("digest").toString());
			return;
		}
		const bool addCore = build == current && info.value("addCore").toBool();
		if (build < current || (build == current && !addCore)) {
			available();
			if (manual)
				tell(trP("更新はありません。現在の実験版は R5.%1 です。", "No updates available. Current build: R5.%1.").arg(current));
			return;
		}
		if (!manual && (!autoAction || !autoAction->isChecked() || active() || !window->isVisible())) {
			available();
			return;
		}
		const QString question = addCore
			? trP("更新の続き（2/2）です。OBS コアと QSV を取得し、GitHub の SHA-256 と照合して再起動しますか？\n録画・配信の冒頭約1～2秒をカットします。ツールから解除できます。",
			      "Finish the update (2/2)? Download OBS core and QSV, verify GitHub SHA-256 and restart.\nThe first 1–2 seconds of recording or streaming will be trimmed. Disable under Tools.")
			: trP("実験版 R5.%1 → R5.%2\n%3\n\nnightly.link 経由で差分を取得し、GitHub の SHA-256 と照合します。OBS を再起動して更新しますか？",
			"Pacing R5.%1 → R5.%2\n%3\n\nDownload the patch via nightly.link, verify its GitHub SHA-256 and restart OBS?").arg(current).arg(build).arg(info.value("note").toString().left(300));
		if (!active() && confirm(question)) {
			query(true, build);
		} else {
			available();
			if (manual && active())
				tell(trP("更新があります。配信や録画などを停止してから再試行してください。", "Update available. Stop all outputs before installing."));
		}
	});
	job->start(root + "/PacingUpdate.exe", {QStringLiteral("check"), QString::number(download)});
}

// Ask the Vulkan loader for the portable layer only in the emulator process.
// An installed OBS layer can otherwise claim this game before capture starts.
void launchVulkan()
{
	if (busy || !window)
		return;
	HANDLE token = nullptr;
	TOKEN_ELEVATION elevation{};
	DWORD returned = 0;
	const bool known = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
			   GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &returned);
	if (token)
		CloseHandle(token);
	if (!known || elevation.TokenIsElevated) {
		tell(trP("Vulkan 用に OBS を管理者権限なしで起動し直してください。",
			 "For Vulkan, restart OBS without administrator privileges."));
		return;
	}

	auto *cfg = obs_frontend_get_app_config();
	const char *last = cfg ? config_get_string(cfg, "Pacing", "PCSX2Path") : nullptr;
	const QString previous = last ? QString::fromUtf8(last) : QString();
	const auto exe = QFileDialog::getOpenFileName(window, trP("起動する PCSX2 を選択", "Select PCSX2 to launch"),
						   previous, "PCSX2 (pcsx2*.exe)");
	if (exe.isEmpty() || !window || !lifetime)
		return;
	const QFileInfo file(exe);
	DWORD kind = 0;
	if (!file.fileName().startsWith("pcsx2", Qt::CaseInsensitive) ||
	    file.suffix().compare("exe", Qt::CaseInsensitive) ||
	    !GetBinaryTypeW(QDir::toNativeSeparators(exe).toStdWString().c_str(), &kind) || kind != SCS_64BIT_BINARY) {
		tell(trP("64ビット版 PCSX2 の実行ファイルを選択してください。", "Select a 64-bit PCSX2 executable."));
		return;
	}

	const auto folder = root + "/pacing-state/vulkan-x64";
	const auto dll = root + "/core/win-capture/data/graphics-hook64-pacing.dll";
	const QString name = QStringLiteral("VK_LAYER_OBS_pacing");
	const QJsonObject layer{{"name", name}, {"type", "GLOBAL"}, {"library_path", QDir::toNativeSeparators(dll)},
				{"api_version", "1.3.216"}, {"implementation_version", "1"},
				{"description", "Pacing portable capture"},
				{"functions", QJsonObject{{"vkNegotiateLoaderLayerInterfaceVersion", "OBS_Negotiate"}}}};
	const auto json = QJsonDocument(QJsonObject{{"file_format_version", "1.1.2"}, {"layer", layer}}).toJson();
	QSaveFile manifest(folder + "/pacing.json");
	if (folder.contains(';') || !QFileInfo::exists(dll) || !QDir().mkpath(folder) ||
	    !manifest.open(QIODevice::WriteOnly) || manifest.write(json) != json.size() || !manifest.commit()) {
		tell(trP("Vulkan 用の設定ファイルを作成できません。", "Could not create the Vulkan layer manifest."));
		return;
	}

	auto env = QProcessEnvironment::systemEnvironment();
	// Preserve user-specified explicit layers. Do not register a system layer.
	const QString key = env.contains("VK_LAYER_PATH") ? "VK_LAYER_PATH" : "VK_ADD_LAYER_PATH";
	const auto prepend = [&env](const QString &k, const QString &value) {
		const auto old = env.value(k);
		env.insert(k, old.isEmpty() ? value : value + ";" + old);
	};
	prepend(key, QDir::toNativeSeparators(folder));
	prepend("VK_INSTANCE_LAYERS", name);
	env.insert("DISABLE_VULKAN_OBS_CAPTURE", "1");
	QProcess game;
	game.setProgram(file.absoluteFilePath());
	game.setWorkingDirectory(file.absolutePath());
	game.setProcessEnvironment(env);
	if (!game.startDetached()) {
		tell(trP("PCSX2 を起動できません。", "Could not start PCSX2."));
		return;
	}
	if (cfg)
		config_set_string(cfg, "Pacing", "PCSX2Path", exe.toUtf8().constData());
	blog(LOG_INFO, "[Pacing] Launched PCSX2 with portable Vulkan layer requested");
}

void setupPreroll()
{
	const auto symbol = GetProcAddress(GetModuleHandleW(L"obs.dll"), "obs_pacing_preroll");
	static_assert(sizeof(preroll) == sizeof(symbol));
	std::memcpy(&preroll, &symbol, sizeof(preroll));
	if (!preroll) {
		blog(LOG_INFO, "[Pacing] OBS core update pending");
		return;
	}
	const auto label = trP("録画・配信開始時の準備（冒頭約1～2秒をカット）",
			       "Warm up encoder on start (trim first 1–2 seconds)");
	auto *action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(label.toUtf8().constData()));
	if (!action)
		return;
	auto *cfg = obs_frontend_get_app_config();
	bool enabled = !cfg || !config_has_user_value(cfg, "Pacing", "Preroll") || config_get_bool(cfg, "Pacing", "Preroll");
	action->setCheckable(true);
	action->setChecked(enabled);
	preroll(enabled ? 1 : 0);
	blog(LOG_INFO, "[Pacing] encoder preroll %s", enabled ? "enabled" : "disabled");
	QObject::connect(action, &QAction::toggled, lifetime.data(), [](bool on) {
		preroll(on ? 1 : 0);
		if (auto *config = obs_frontend_get_app_config())
			config_set_bool(config, "Pacing", "Preroll", on);
	});

	// Only poll while the encoder is actually warming up.
	preparingTimer = new QTimer(lifetime.data());
	QObject::connect(preparingTimer.data(), &QTimer::timeout, lifetime.data(), [] {
		if (!window || !preroll(-1)) {
			preparingTimer->stop();
			return;
		}
		window->statusBar()->showMessage(trP("エンコーダー準備中（冒頭をカットしています）",
						      "Preparing encoder (discarding startup frames)"), 250);
	});
}

void eventCallback(enum obs_frontend_event event, void *)
{
	if ((event == OBS_FRONTEND_EVENT_RECORDING_STARTED || event == OBS_FRONTEND_EVENT_STREAMING_STARTED) &&
	    preparingTimer && preroll(-1))
		preparingTimer->start(100);
	if (event == OBS_FRONTEND_EVENT_EXIT) {
		delete lifetime.data();
		return;
	}
	if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING || lifetime)
		return;
	window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (!window)
		return;
	auto *menu = window->findChild<QMenu *>("menuBasic_MainMenu_Help");
	auto *upstream = window->findChild<QAction *>("actionCheckForUpdates");
	if (!menu || !upstream) {
		blog(LOG_ERROR, "[Pacing] Could not locate Help menu");
		return;
	}
	lifetime = new QObject(window);
	setupPreroll();
	const auto launchLabel = trP("PCSX2 を起動（Vulkan 実験版）…", "Launch PCSX2 (Vulkan Pacing)…");
	auto *launch = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(launchLabel.toUtf8().constData()));
	if (launch)
		QObject::connect(launch, &QAction::triggered, lifetime.data(), launchVulkan);
	upstream->setVisible(false);
	checkAction = new QAction(trP("更新を確認（実験版 R5.%1）", "Check for Updates (Pacing R5.%1)").arg(current), lifetime);
	if (!preroll)
		checkAction->setText(trP("R5.%1 の更新を完了（2/2）…", "Finish R5.%1 Update (2/2)…").arg(current));
	undoAction = new QAction(trP("実験版を前の状態に戻す…", "Restore Previous Pacing Build…"), lifetime);
	menu->insertAction(upstream, checkAction);
	menu->insertAction(upstream, undoAction);
	QObject::connect(checkAction.data(), &QAction::triggered, lifetime.data(), [] { query(true); });
	QObject::connect(undoAction.data(), &QAction::triggered, lifetime.data(), [] {
		if (!busy && confirm(trP("OBS を終了し、前回の更新前の状態に戻して再起動しますか？",
					 "Restart OBS and restore the backup from before the last update?"))) {
			busy = true;
			finishUpdate("restore", "backup");
		}
	});
	blog(LOG_INFO, "[Pacing] R5.%d portable updater ready", current);
	auto *cfg = obs_frontend_get_app_config();
	autoAction = new QAction(trP("起動時に実験版の更新を確認", "Check for Pacing Updates on Startup"), lifetime);
	autoAction->setCheckable(true);
	autoAction->setChecked(cfg && config_get_bool(cfg, "Pacing", "AutoCheck"));
	if (cfg && !config_has_user_value(cfg, "Pacing", "AutoCheck"))
		autoAction->setChecked(config_get_bool(cfg, "General", "EnableAutoUpdates"));
	menu->insertAction(undoAction, autoAction);
	QObject::connect(autoAction.data(), &QAction::toggled, lifetime.data(), [](bool enabled) {
		auto *config = obs_frontend_get_app_config();
		if (config)
			config_set_bool(config, "Pacing", "AutoCheck", enabled);
	});
	if (!preroll) {
		window->statusBar()->showMessage(trP("更新は途中です。ヘルプから更新を完了してください。",
						      "Finish the pending core update under Help."), 15000);
	}
	if (autoAction->isChecked())
		QTimer::singleShot(preroll ? 8000 : 2000, lifetime.data(), [] { query(false); });
}
} // namespace

bool obs_module_load(void)
{
	root = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../..");
	QFile build(root + "/plugins/pacing-update/data/build.txt");
	if (!QFile::exists(root + "/portable_mode.txt") || !QFile::exists(root + "/disable_updater.txt") ||
	    !build.open(QIODevice::ReadOnly))
		return false;
	current = build.readAll().trimmed().toInt();
	if (current <= 0)
		return false;
	obs_frontend_add_event_callback(eventCallback, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(eventCallback, nullptr);
	delete lifetime.data();
}

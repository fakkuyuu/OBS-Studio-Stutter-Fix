// SPDX-License-Identifier: GPL-2.0-or-later
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QTimer>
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
		if (build <= current) {
			available();
			if (manual)
				tell(trP("更新はありません。現在の実験版は R3.%1 です。", "No updates available. Current build: R3.%1.").arg(current));
			return;
		}
		if (!manual && (!autoAction || !autoAction->isChecked() || active() || !window->isVisible())) {
			available();
			return;
		}
		const QString question = trP("実験版 R3.%1 → R3.%2\n%3\n\nnightly.link 経由で差分を取得し、GitHub の SHA-256 と照合します。OBS を再起動して更新しますか？",
			"Pacing R3.%1 → R3.%2\n%3\n\nDownload the patch via nightly.link, verify its GitHub SHA-256 and restart OBS?").arg(current).arg(build).arg(info.value("note").toString().left(300));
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

void eventCallback(enum obs_frontend_event event, void *)
{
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
	upstream->setVisible(false);
	checkAction = new QAction(trP("更新を確認（実験版 R3.%1）", "Check for Updates (Pacing R3.%1)").arg(current), lifetime);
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
	blog(LOG_INFO, "[Pacing] R3.%d portable updater ready", current);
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
	if (autoAction->isChecked())
		QTimer::singleShot(8000, lifetime.data(), [] { query(false); });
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

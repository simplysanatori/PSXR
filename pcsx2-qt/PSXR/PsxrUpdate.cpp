// SPDX-License-Identifier: GPL-3.0-or-later

#include "PSXR/PsxrUpdate.h"

#include "QtHost.h"
#include "QtUtils.h"

#include "pcsx2/BuildVersion.h"
#include "pcsx2/Host.h"

#include "common/Console.h"
#include "common/HTTPDownloader.h"

#include "vr/release_check.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QWidget>

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace RC = VR::ReleaseCheck;

namespace
{
	std::unique_ptr<HTTPDownloader> s_http;

	QString Tr(const char* text)
	{
		return QCoreApplication::translate("PsxrUpdate", text);
	}

	// The words are Boto VR's.
	void Answer(QWidget* window, bool asked, s32 status, const std::vector<u8>& data)
	{
		std::string tag;
		if (status == HTTPDownloader::HTTP_STATUS_OK)
		{
			const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(reinterpret_cast<const char*>(data.data()), data.size()));
			tag = doc.object().value(QStringLiteral("tag_name")).toString().toStdString();
		}
		if (!RC::IsNewer(tag, BuildVersion::GitTag))
		{
			// 404: no release yet, or pre-releases only.
			Console.WriteLn("PSXR update: nothing newer (HTTP %d, latest '%s')", status, tag.c_str());
			if (asked)
			{
				const bool known = !tag.empty() || status == 404;
				QMessageBox::information(window, Tr("Check for Updates"), // draft
					known ? Tr("PSXR is up to date.") : Tr("Could not check for updates.")); // draft
			}
			return;
		}
		// Not over a game or a window that is not on screen; asked again tomorrow.
		if (!asked && (!window->isVisible() || window->isMinimized() || QtHost::IsVMValid() || QApplication::activeModalWidget()))
			return;

		const std::string version(RC::Bare(tag));
		QMessageBox box(window);
		box.setWindowTitle(Tr("Update Available"));
		box.setIcon(QMessageBox::Information);
		box.setText(Tr("Update %1 for PSXR is available.\nYou have version %2.")
				.arg(QString::fromStdString(version), QString::fromUtf8(BuildVersion::GitTag)));
		QPushButton* const github = box.addButton(Tr("Open GitHub"), QMessageBox::ActionRole);
		QPushButton* const later = box.addButton(Tr("Not Now"), QMessageBox::RejectRole);
		box.setDefaultButton(github);
		box.setEscapeButton(later);
		box.exec();
		if (box.clickedButton() == github)
			QtUtils::OpenURL(window, QUrl(QString::fromStdString(std::string(RC::kReleasePage) + tag)));
	}
} // namespace

bool PsxrUpdate::IsSupported()
{
#if defined(PSXR_RELEASE_BUILD) && (defined(_M_X86) || defined(__x86_64__))
	return true;
#else
	return false;
#endif
}

void PsxrUpdate::Check(QWidget* window, bool asked)
{
	if (!IsSupported() || s_http)
		return;
	const s64 now = QDateTime::currentSecsSinceEpoch();
	if (!asked && !RC::Due(now, std::atoll(Host::GetBaseStringSettingValue("AutoUpdater", "PsxrLastCheck", "0").c_str())))
		return;
	Host::SetBaseStringSettingValue("AutoUpdater", "PsxrLastCheck", std::to_string(now).c_str());
	Host::CommitBaseSettingChanges();

	s_http = HTTPDownloader::Create("PSXR/" + std::string(BuildVersion::GitTag));
	if (!s_http)
		return;
	// The answer arrives inside PollRequests: it is kept until the downloader is gone, since the box runs its own loop.
	struct Result
	{
		s32 status = 0;
		std::vector<u8> data;
	};
	auto result = std::make_shared<Result>();
	s_http->CreateRequest(RC::kLatestUrl, [result](s32 status, const std::string&, std::vector<u8> data) {
		result->status = status;
		result->data = std::move(data);
	});
	QTimer* const poll = new QTimer(window);
	QObject::connect(poll, &QObject::destroyed, [] { s_http.reset(); });
	QObject::connect(poll, &QTimer::timeout, window, [poll, window, asked, result] {
		s_http->PollRequests();
		if (s_http->HasAnyRequests())
			return;
		poll->stop();
		poll->deleteLater();
		s_http.reset();
		Answer(window, asked, result->status, result->data);
	});
	poll->start(100);
}

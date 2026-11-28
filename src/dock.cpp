#include "dock.hpp"

#include <obs-module.h>

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QMetaObject>
#include <QPointer>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStyle>
#include <QTime>
#include <QVBoxLayout>
#include <tuple>

TipplyDock::TipplyDock(QWidget *parent) : QWidget(parent)
{
	setObjectName("TipplyDock");
	setMinimumSize(240, 240);
	setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	setStyleSheet(R"(
		QWidget#TipplyDock, QWidget#DockContent { background: #0e0e0e; color: #ffffff; }
		QScrollArea#DockScroll { background: #0e0e0e; border: none; }
		QFrame#Card { background: #1a1919; border: 1px solid #262626; border-radius: 10px; }
		QLabel#SectionLabel { color: #adaaaa; font-size: 10px; font-weight: 700; }
		QLabel#MutedText { color: #777575; font-size: 11px; }
		QLineEdit {
			background: #000000; color: #ffffff; border: 1px solid #262626;
			border-radius: 8px; padding: 7px 10px; font-size: 12px;
		}
		QLineEdit:focus { border-color: #6bff8f; }
		QPushButton#GhostBtn {
			background: #0e0e0e; color: #adaaaa; border: 1px solid #262626;
			border-radius: 6px; padding: 4px 10px; font-size: 11px; font-weight: 600;
		}
		QPushButton#GhostBtn:hover { background: #201f1f; color: #ffffff; }
		QPushButton#WarnBtn {
			background: #0e0e0e; color: #ff7351; border: 1px solid #ff7351;
			border-radius: 6px; padding: 4px 10px; font-size: 11px; font-weight: 600;
		}
		QPushButton#MasterStart {
			background: #6bff8f; color: #004a1d; border: none;
			border-radius: 8px; padding: 9px; font-size: 13px; font-weight: 700;
		}
		QPushButton#MasterStart:hover { background: #5bf083; }
		QPushButton#MasterStop {
			background: #ff7351; color: #450900; border: none;
			border-radius: 8px; padding: 9px; font-size: 13px; font-weight: 700;
		}
		QPushButton#MasterStop:hover { background: #e55b3a; }
		QPlainTextEdit {
			background: #000000; color: #e5e5e5; border: 1px solid #262626;
			border-radius: 6px; padding: 6px; font-family: Consolas, monospace; font-size: 11px;
		}
	)");

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	auto *scroll = new QScrollArea(this);
	scroll->setObjectName("DockScroll");
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	auto *content = new QWidget();
	content->setObjectName("DockContent");
	scroll->setWidget(content);
	outer->addWidget(scroll);

	auto *root = new QVBoxLayout(content);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Header + status
	auto *header_row = new QHBoxLayout();
	auto *title = new QLabel("Tipply → StreamElements by mvjlo");
	title->setStyleSheet("font-size: 13px; font-weight: 700; color: #ffffff;");
	header_row->addWidget(title);
	header_row->addStretch();

	auto *status_pill = new QWidget();
	status_pill->setStyleSheet("background: #131313; border: 1px solid #262626; border-radius: 10px;");
	auto *pill_lay = new QHBoxLayout(status_pill);
	pill_lay->setContentsMargins(8, 3, 8, 3);
	pill_lay->setSpacing(6);
	status_dot_ = new QLabel();
	status_dot_->setFixedSize(7, 7);
	status_dot_->setStyleSheet("background: #ff7351; border-radius: 3px;");
	status_label_ = new QLabel("Rozłączono");
	status_label_->setStyleSheet("font-size: 11px; font-weight: 600; color: #ffffff; border: none;");
	pill_lay->addWidget(status_dot_);
	pill_lay->addWidget(status_label_);
	header_row->addWidget(status_pill);
	root->addLayout(header_row);

	// Form card
	auto *form_card = new QFrame();
	form_card->setObjectName("Card");
	auto *form_lay = new QVBoxLayout(form_card);
	form_lay->setContentsMargins(12, 12, 12, 12);
	form_lay->setSpacing(8);

	auto make_field = [&](const char *label, const char *ph, QLineEdit *&out) {
		auto *lbl = new QLabel(label);
		lbl->setObjectName("SectionLabel");
		out = new QLineEdit();
		out->setPlaceholderText(ph);
		out->setEchoMode(QLineEdit::Password);
		form_lay->addWidget(lbl);
		form_lay->addWidget(out);
	};

	make_field("STREAMELEMENTS ACCOUNT ID", "Wklej Account ID", channel_edit_);
	make_field("STREAMELEMENTS JWT", "Wklej JWT Token", jwt_edit_);
	make_field("LINK DO WIDGETU TIPPLY", "https://widgets.tipply.pl/TIP_ALERT/...", tipply_edit_);

	auto *ctrl_row = new QHBoxLayout();
	ctrl_row->setSpacing(6);
	show_btn_ = new QPushButton("Pokaż");
	show_btn_->setObjectName("GhostBtn");
	help_btn_ = new QPushButton("Instrukcja");
	help_btn_->setObjectName("GhostBtn");
	clear_btn_ = new QPushButton("Wyczyść");
	clear_btn_->setObjectName("GhostBtn");
	ctrl_row->addWidget(show_btn_);
	ctrl_row->addWidget(help_btn_);
	ctrl_row->addWidget(clear_btn_);
	ctrl_row->addStretch();
	form_lay->addLayout(ctrl_row);

	help_box_ = new QWidget();
	help_box_->setVisible(false);
	help_box_->setStyleSheet("background: #0e0e0e; border: 1px solid #262626; border-radius: 6px;");
	auto *help_lay = new QVBoxLayout(help_box_);
	help_lay->setContentsMargins(8, 8, 8, 8);
	help_lay->setSpacing(3);
	auto *h1 = new QLabel("1. StreamElements: Profil → My account → Channels → skopiuj Account ID i JWT.");
	auto *h2 = new QLabel("2. Tipply: wklej link do widgetu alertów (ten sam co do OBS).");
	h1->setWordWrap(true);
	h2->setWordWrap(true);
	h1->setStyleSheet("color: #adaaaa; font-size: 11px; border: none;");
	h2->setStyleSheet("color: #adaaaa; font-size: 11px; border: none;");
	help_lay->addWidget(h1);
	help_lay->addWidget(h2);
	form_lay->addWidget(help_box_);

	master_btn_ = new QPushButton("Uruchom");
	master_btn_->setObjectName("MasterStart");
	form_lay->addWidget(master_btn_);
	root->addWidget(form_card);

	// Stats strip
	auto *stats_row = new QHBoxLayout();
	stats_row->setSpacing(6);
	auto make_stat = [&](const char *lbl_txt, const char *val_txt, const char *color, QLabel *&val_out,
			     QLabel *meta_out = nullptr, QPushButton *extra = nullptr) {
		auto *card = new QFrame();
		card->setObjectName("Card");
		auto *lay = new QVBoxLayout(card);
		lay->setContentsMargins(10, 8, 10, 8);
		lay->setSpacing(2);
		auto *top = new QHBoxLayout();
		auto *lbl = new QLabel(lbl_txt);
		lbl->setObjectName("SectionLabel");
		top->addWidget(lbl);
		if (extra) {
			top->addStretch();
			top->addWidget(extra);
		}
		lay->addLayout(top);
		val_out = new QLabel(val_txt);
		val_out->setStyleSheet(QString("font-size: 14px; font-weight: 700; color: %1;").arg(color));
		val_out->setMinimumWidth(0);
		val_out->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		lay->addWidget(val_out);
		if (meta_out) {
			meta_out->setMinimumWidth(0);
			meta_out->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
			lay->addWidget(meta_out);
		}
		stats_row->addWidget(card, 1);
	};

	auto *reset_btn = new QPushButton("Reset");
	reset_btn->setObjectName("GhostBtn");
	stat_last_msg_ = new QLabel("-");
	stat_last_msg_->setObjectName("MutedText");
	make_stat("DONEJTY", "0", "#ffffff", stat_count_);
	make_stat("SUMA", "0.00 zł", "#6bff8f", stat_sum_);
	make_stat("OSTATNI", "Brak wpłat", "#adaaaa", stat_last_, stat_last_msg_, reset_btn);
	root->addLayout(stats_row);

	// Test row
	auto *test_card = new QFrame();
	test_card->setObjectName("Card");
	auto *test_lay = new QHBoxLayout(test_card);
	test_lay->setContentsMargins(12, 8, 12, 8);
	auto *test_lbl = new QLabel("TEST:");
	test_lbl->setObjectName("SectionLabel");
	test_lay->addWidget(test_lbl);
	test_lay->addStretch();
	for (const auto &item : {std::tuple{"5 zł", 5.0, "Test za piątaka"},
				  std::tuple{"20 zł", 20.0, "Test za dwie dyszki"},
				  std::tuple{"100 zł", 100.0, "Test za stówę"}}) {
		const char *lbl = std::get<0>(item);
		double amt = std::get<1>(item);
		const char *msg = std::get<2>(item);
		auto *btn = new QPushButton(lbl);
		btn->setObjectName("GhostBtn");
		connect(btn, &QPushButton::clicked, this, [this, amt, msg]() { fire_test(amt, msg); });
		test_lay->addWidget(btn);
	}
	root->addWidget(test_card);

	// Log card
	auto *log_card = new QFrame();
	log_card->setObjectName("Card");
	auto *log_lay = new QVBoxLayout(log_card);
	log_lay->setContentsMargins(12, 10, 12, 10);
	log_lay->setSpacing(6);
	auto *log_hdr = new QHBoxLayout();
	auto *log_lbl = new QLabel("DZIENNIK ZDARZEŃ");
	log_lbl->setObjectName("SectionLabel");
	auto *copy_logs_btn = new QPushButton("Kopiuj");
	copy_logs_btn->setObjectName("GhostBtn");
	auto *clear_logs_btn = new QPushButton("Wyczyść");
	clear_logs_btn->setObjectName("GhostBtn");
	log_hdr->addWidget(log_lbl);
	log_hdr->addStretch();
	log_hdr->addWidget(copy_logs_btn);
	log_hdr->addWidget(clear_logs_btn);
	log_lay->addLayout(log_hdr);

	log_view_ = new QPlainTextEdit();
	log_view_->setReadOnly(true);
	log_view_->setMaximumBlockCount(100);
	log_view_->setMinimumHeight(80);
	log_view_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	log_lay->addWidget(log_view_, 1);
	root->addWidget(log_card, 1);

	// Bridge setup
	QPointer<TipplyDock> self(this);
	BridgeCallbacks cbs;
	cbs.on_status = [self](ConnectionState st, const std::string &txt) {
		QString qtxt = QString::fromStdString(txt);
		QMetaObject::invokeMethod(
			qApp,
			[self, st, qtxt]() {
				if (self)
					self->set_status(st, qtxt);
			},
			Qt::QueuedConnection);
	};
	cbs.on_log = [self](LogTag tag, const std::string &txt) {
		QString qtxt = QString::fromStdString(txt);
		QMetaObject::invokeMethod(
			qApp,
			[self, tag, qtxt]() {
				if (self)
					self->append_log(tag, qtxt);
			},
			Qt::QueuedConnection);
	};
	cbs.on_donation = [self](const std::string &nick, double pln, const std::string &msg) {
		QString qnick = QString::fromStdString(nick);
		QString qmsg = QString::fromStdString(msg);
		QMetaObject::invokeMethod(
			qApp,
			[self, qnick, pln, qmsg]() {
				if (!self)
					return;
				self->count_++;
				self->sum_pln_ += pln;
				self->stat_count_->setText(QString::number(self->count_));
				self->stat_sum_->setText(QString::number(self->sum_pln_, 'f', 2) + " zł");
				self->stat_last_->setText(QString("%1 (%2 zł)").arg(qnick).arg(pln, 0, 'f', 2));
				self->stat_last_msg_->setText(
					qmsg.isEmpty() ? "(brak wiadomości)" : QString("\"%1\"").arg(qmsg));
			},
			Qt::QueuedConnection);
	};
	cbs.on_stopped = [self]() {
		QMetaObject::invokeMethod(
			qApp,
			[self]() {
				if (!self)
					return;
				self->master_btn_->setText("Uruchom");
				self->master_btn_->setObjectName("MasterStart");
				self->master_btn_->style()->unpolish(self->master_btn_);
				self->master_btn_->style()->polish(self->master_btn_);
			},
			Qt::QueuedConnection);
	};
	bridge_ = std::make_unique<TipplyBridge>(std::move(cbs));

	auto reset_confirm_show = [this]() {
		if (confirm_show_) {
			confirm_show_ = false;
			show_btn_->setText(show_secrets_ ? "Ukryj" : "Pokaż");
			show_btn_->setObjectName("GhostBtn");
			show_btn_->style()->unpolish(show_btn_);
			show_btn_->style()->polish(show_btn_);
		}
	};
	auto reset_confirm_clear = [this]() {
		if (confirm_clear_) {
			confirm_clear_ = false;
			clear_btn_->setText("Wyczyść");
			clear_btn_->setObjectName("GhostBtn");
			clear_btn_->style()->unpolish(clear_btn_);
			clear_btn_->style()->polish(clear_btn_);
		}
	};

	for (auto *ed : {channel_edit_, jwt_edit_, tipply_edit_}) {
		connect(ed, &QLineEdit::textEdited, this, [reset_confirm_show, reset_confirm_clear]() {
			reset_confirm_show();
			reset_confirm_clear();
		});
		connect(ed, &QLineEdit::editingFinished, this, [this]() { save_config(); });
	}

	connect(show_btn_, &QPushButton::clicked, this, [this, reset_confirm_clear]() {
		reset_confirm_clear();
		if (show_secrets_) {
			show_secrets_ = false;
			confirm_show_ = false;
		} else if (confirm_show_) {
			show_secrets_ = true;
			confirm_show_ = false;
		} else {
			confirm_show_ = true;
		}
		auto mode = show_secrets_ ? QLineEdit::Normal : QLineEdit::Password;
		channel_edit_->setEchoMode(mode);
		jwt_edit_->setEchoMode(mode);
		tipply_edit_->setEchoMode(mode);

		show_btn_->setText(show_secrets_ ? "Ukryj" : (confirm_show_ ? "Na pewno?" : "Pokaż"));
		show_btn_->setObjectName(confirm_show_ ? "WarnBtn" : "GhostBtn");
		show_btn_->style()->unpolish(show_btn_);
		show_btn_->style()->polish(show_btn_);
	});

	connect(help_btn_, &QPushButton::clicked, this, [this]() {
		help_box_->setVisible(!help_box_->isVisible());
	});

	connect(clear_btn_, &QPushButton::clicked, this, [this, reset_confirm_show]() {
		reset_confirm_show();
		if (confirm_clear_) {
			confirm_clear_ = false;
			stop_bridge();
			channel_edit_->clear();
			jwt_edit_->clear();
			tipply_edit_->clear();
			save_config();
			append_log(LogTag::Sys, "Wyczyszczono zapisane dane.");
			clear_btn_->setText("Wyczyść");
			clear_btn_->setObjectName("GhostBtn");
		} else {
			confirm_clear_ = true;
			clear_btn_->setText("Na pewno?");
			clear_btn_->setObjectName("WarnBtn");
		}
		clear_btn_->style()->unpolish(clear_btn_);
		clear_btn_->style()->polish(clear_btn_);
	});

	connect(master_btn_, &QPushButton::clicked, this, &TipplyDock::toggle_running);

	connect(reset_btn, &QPushButton::clicked, this, [this]() {
		count_ = 0;
		sum_pln_ = 0.0;
		stat_count_->setText("0");
		stat_sum_->setText("0.00 zł");
		stat_last_->setText("Brak wpłat");
		stat_last_msg_->setText("-");
		append_log(LogTag::Sys, "Zresetowano statystyki sesji.");
	});

	connect(copy_logs_btn, &QPushButton::clicked, this, [this]() {
		QApplication::clipboard()->setText(log_view_->toPlainText());
	});

	connect(clear_logs_btn, &QPushButton::clicked, log_view_, &QPlainTextEdit::clear);

	load_config();
	append_log(LogTag::Sys, "Wprowadź dane i uruchom.");
}

TipplyDock::~TipplyDock()
{
	if (bridge_)
		bridge_->stop();
}

void TipplyDock::start_if_configured()
{
	if (bridge_ && !bridge_->is_running() && !channel_edit_->text().trimmed().isEmpty() &&
	    !jwt_edit_->text().trimmed().isEmpty() && !tipply_edit_->text().trimmed().isEmpty()) {
		append_log(LogTag::Sys, "Wykryto zapisane dane. Automatyczne uruchamianie...");
		toggle_running();
	}
}

void TipplyDock::stop_bridge()
{
	if (!bridge_)
		return;
	bool was_running = bridge_->is_running();
	bridge_->stop();
	if (was_running) {
		master_btn_->setText("Uruchom");
		master_btn_->setObjectName("MasterStart");
		master_btn_->style()->unpolish(master_btn_);
		master_btn_->style()->polish(master_btn_);
	}
}

void TipplyDock::load_config()
{
	char *path = obs_module_config_path("config.json");
	if (!path)
		return;
	obs_data_t *data = obs_data_create_from_json_file(path);
	bfree(path);
	if (!data)
		return;
	channel_edit_->setText(QString::fromUtf8(obs_data_get_string(data, "channel")));
	std::string raw_jwt = obs_data_get_string(data, "jwt");
	std::string plain_jwt = unprotect_secret(raw_jwt);
	jwt_edit_->setText(QString::fromUtf8(plain_jwt.c_str(), (int)plain_jwt.size()));
	tipply_edit_->setText(QString::fromUtf8(obs_data_get_string(data, "tipply")));
	obs_data_release(data);

	if (!raw_jwt.empty() && plain_jwt.empty()) {
		append_log(LogTag::Err,
			   "Nie udało się odszyfrować zapisanego tokenu JWT. Wklej JWT ponownie.");
	} else if (!raw_jwt.empty() && raw_jwt.rfind(kDpapiPrefix, 0) != 0 && !plain_jwt.empty()) {
		save_config();
	}
}

void TipplyDock::save_config()
{
	char *path = obs_module_config_path("config.json");
	if (!path)
		return;
	QFileInfo fi(QString::fromUtf8(path));
	QDir().mkpath(fi.absolutePath());

	std::string plain_jwt = jwt_edit_->text().toUtf8().toStdString();
	std::string stored_jwt = plain_jwt.empty() ? std::string() : protect_secret(plain_jwt);
	if (!plain_jwt.empty() && stored_jwt.empty()) {
		append_log(LogTag::Err,
			   "Ostrzeżenie: nie udało się zaszyfrować JWT przez DPAPI - zapisano jawnym tekstem.");
		stored_jwt = plain_jwt;
	}

	obs_data_t *data = obs_data_create();
	obs_data_set_string(data, "channel", channel_edit_->text().toUtf8().constData());
	obs_data_set_string(data, "jwt", stored_jwt.c_str());
	obs_data_set_string(data, "tipply", tipply_edit_->text().toUtf8().constData());
	obs_data_save_json_safe(data, path, "tmp", "bak");
	obs_data_release(data);
	bfree(path);
}

void TipplyDock::set_status(ConnectionState state, const QString &text)
{
	const char *dot_color = "#ff7351";
	if (state == ConnectionState::Online)
		dot_color = "#6bff8f";
	else if (state == ConnectionState::Connecting)
		dot_color = "#f59e0b";
	status_dot_->setStyleSheet(QString("background: %1; border-radius: 3px;").arg(dot_color));
	status_label_->setText(text);
}

void TipplyDock::append_log(LogTag tag, const QString &text)
{
	const char *badge = "SYS";
	if (tag == LogTag::Tip)
		badge = "TIP";
	else if (tag == LogTag::Se)
		badge = "SE";
	else if (tag == LogTag::Err)
		badge = "ERR";
	QString ts = QTime::currentTime().toString("HH:mm:ss");
	log_view_->appendPlainText(QString("[%1] [%2] %3").arg(ts, badge, text));
}

void TipplyDock::toggle_running()
{
	if (bridge_->is_running()) {
		bridge_->stop();
		master_btn_->setText("Uruchom");
		master_btn_->setObjectName("MasterStart");
	} else {
		save_config();
		master_btn_->setText("Zatrzymaj");
		master_btn_->setObjectName("MasterStop");
		bridge_->start(channel_edit_->text().toStdString(), jwt_edit_->text().toStdString(),
			       tipply_edit_->text().toStdString());
	}
	master_btn_->style()->unpolish(master_btn_);
	master_btn_->style()->polish(master_btn_);
}

void TipplyDock::fire_test(double amount_pln, const QString &msg)
{
	constexpr char kTestNick[] = "mvjlo_";
	save_config();
	bridge_->send_test(channel_edit_->text().toStdString(), jwt_edit_->text().toStdString(), kTestNick,
			   amount_pln, msg.toStdString());
}

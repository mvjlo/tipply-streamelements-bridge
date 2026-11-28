#pragma once

#include "bridge.hpp"

#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QWidget>
#include <cstdint>
#include <memory>

class TipplyDock : public QWidget {
	Q_OBJECT

public:
	explicit TipplyDock(QWidget *parent = nullptr);
	~TipplyDock() override;

	void start_if_configured();
	void stop_bridge();

private:
	void load_config();
	void save_config();
	void set_status(ConnectionState state, const QString &text);
	void append_log(LogTag tag, const QString &text);
	void toggle_running();
	void fire_test(double amount_pln, const QString &msg);

	QLineEdit *channel_edit_{nullptr};
	QLineEdit *jwt_edit_{nullptr};
	QLineEdit *tipply_edit_{nullptr};

	QPushButton *show_btn_{nullptr};
	QPushButton *help_btn_{nullptr};
	QPushButton *clear_btn_{nullptr};
	QPushButton *master_btn_{nullptr};
	QWidget *help_box_{nullptr};

	QLabel *status_dot_{nullptr};
	QLabel *status_label_{nullptr};
	QLabel *stat_count_{nullptr};
	QLabel *stat_sum_{nullptr};
	QLabel *stat_last_{nullptr};
	QLabel *stat_last_msg_{nullptr};
	QPlainTextEdit *log_view_{nullptr};

	bool show_secrets_{false};
	bool confirm_show_{false};
	bool confirm_clear_{false};
	uint64_t count_{0};
	double sum_pln_{0.0};

	std::unique_ptr<TipplyBridge> bridge_;
};

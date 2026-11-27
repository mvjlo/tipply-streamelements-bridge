#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

enum class ConnectionState {
	Disconnected,
	Connecting,
	Online,
	Error,
};

enum class LogTag {
	Sys,
	Tip,
	Se,
	Err,
};

struct BridgeCallbacks {
	std::function<void(ConnectionState, const std::string &)> on_status;
	std::function<void(LogTag, const std::string &)> on_log;
	std::function<void(const std::string &nick, double amount_pln, const std::string &msg)> on_donation;
	std::function<void()> on_stopped;
};

class TipplyBridge {
public:
	explicit TipplyBridge(BridgeCallbacks callbacks);
	~TipplyBridge();

	TipplyBridge(const TipplyBridge &) = delete;
	TipplyBridge &operator=(const TipplyBridge &) = delete;

	void start(const std::string &channel, const std::string &jwt, const std::string &tipply_raw);
	void stop();
	void send_test(const std::string &channel, const std::string &jwt, const std::string &nick, double amount_pln,
		       const std::string &msg);
	bool is_running() const { return running_.load(); }

private:
	void run_loop(std::string channel, std::string jwt, std::string widget_id);

	BridgeCallbacks cb_;
	std::atomic<bool> running_{false};
	std::atomic<bool> stop_requested_{false};
	std::mutex handle_mutex_;
	void *active_request_{nullptr};
	std::thread worker_;
	std::thread test_worker_;
};

std::string parse_widget_id(const std::string &raw);

#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>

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
	struct TipJob {
		std::string nick;
		double amount_pln = 0.0;
		std::string message;
		std::string email;
		std::string tx_id;
	};

	struct HttpResponse {
		int status = 0;
		std::string body;
		std::string error;
	};

	void run_loop(std::string channel, std::string jwt, std::string widget_id);
	void se_loop(std::string channel, std::string jwt);
	void handle_sse_alert(const std::string &json);
	bool stream_sse(const std::string &ticket);
	void stop_test();
	void request_stop();
	void abort_requests(std::unordered_set<void *> &handle_set);
	void signal_fatal_error(const std::string &status_text);
	HttpResponse http_request(const std::wstring &host, const std::wstring &method, const std::wstring &path,
				  const std::wstring &headers, const std::string &body,
				  const std::atomic<bool> &abort_flag, std::unordered_set<void *> &handle_set,
				  void *existing_conn = nullptr);
	int send_to_se(const std::string &channel, const std::string &jwt, const std::string &nick, double amount_pln,
		       const std::string &message, const std::string &email, const std::string &tx_id,
		       const std::atomic<bool> &abort_flag, std::unordered_set<void *> &handle_set,
		       void *existing_conn = nullptr);
	bool acquire_instance_mutex();
	void release_instance_mutex();

	BridgeCallbacks cb_;
	std::atomic<bool> running_{false};
	std::atomic<bool> stop_requested_{false};
	std::atomic<bool> test_stop_requested_{false};

	std::mutex handle_mutex_;
	std::unordered_set<void *> active_requests_;
	std::unordered_set<void *> active_test_requests_;

	std::mutex stop_mutex_;
	std::condition_variable stop_cv_;

	std::mutex queue_mutex_;
	std::condition_variable queue_cv_;
	std::deque<TipJob> se_queue_;
	std::unordered_set<std::string> queued_ids_;
	std::unordered_set<std::string> processed_ids_;
	std::deque<std::string> processed_order_;

	void *instance_mutex_{nullptr};
	std::thread worker_;
	std::thread se_worker_;
	std::thread test_worker_;
};

inline constexpr char kDpapiPrefix[] = "dpapi:";

std::string parse_widget_id(const std::string &raw);
std::string protect_secret(const std::string &plain);
std::string unprotect_secret(const std::string &stored);

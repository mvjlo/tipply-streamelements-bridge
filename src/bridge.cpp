#include "bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dpapi.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <obs.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr wchar_t kUserAgent[] = L"Mozilla/5.0";
constexpr wchar_t kTipplyHost[] = L"tipply.pl";
constexpr wchar_t kTipplyEventsHost[] = L"events.tipply.pl";
constexpr wchar_t kSeHost[] = L"api.streamelements.com";
constexpr wchar_t kInstanceMutexName[] = L"Local\\TipplyToStreamElementsBridge_Active";

constexpr char kSeProvider[] = "mvjlo";
constexpr char kSeCurrency[] = "PLN";
constexpr char kDefaultNick[] = "Anonim";

constexpr DWORD kHttpResolveTimeoutMs = 10000;
constexpr DWORD kHttpConnectTimeoutMs = 15000;
constexpr DWORD kHttpSendTimeoutMs = 15000;
constexpr DWORD kHttpReceiveTimeoutMs = 15000;
constexpr DWORD kSseReceiveTimeoutMs = 300000; // 5 min

constexpr int kBackoffInitialMs = 1000;
constexpr int kBackoffMaxMs = 30000;
constexpr int kMaxSeRetries = 10;
constexpr auto kOnlineResetThreshold = std::chrono::seconds(60);

constexpr size_t kMaxHttpBodyBytes = 1024 * 1024;    // 1 MB
constexpr size_t kMaxSseBufferBytes = 256 * 1024;    // 256 KB
constexpr size_t kMaxSseDataBytes = 128 * 1024;      // 128 KB
constexpr size_t kMaxProcessedIds = 5000;

std::wstring to_wide(const std::string &s)
{
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	if (len <= 0)
		return {};
	std::wstring out((size_t)len, L'\0');
	int written = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len);
	if (written <= 0)
		return {};
	return out;
}

std::string trim(const std::string &s)
{
	size_t a = 0;
	while (a < s.size() && std::isspace((unsigned char)s[a]))
		a++;
	size_t b = s.size();
	while (b > a && std::isspace((unsigned char)s[b - 1]))
		b--;
	return s.substr(a, b - a);
}

std::string strip_bearer(const std::string &raw)
{
	std::string t = trim(raw);
	if (t.size() >= 7 && _strnicmp(t.c_str(), "bearer ", 7) == 0)
		return trim(t.substr(7));
	return t;
}

bool is_valid_id_token(const std::string &s, size_t max_len)
{
	if (s.empty() || s.size() > max_len)
		return false;
	return std::all_of(s.begin(), s.end(), [](unsigned char c) {
		return std::isalnum(c) || c == '-' || c == '_';
	});
}

bool is_valid_jwt_token(const std::string &s)
{
	if (s.empty() || s.size() > 4096)
		return false;
	return std::all_of(s.begin(), s.end(), [](unsigned char c) {
		return std::isalnum(c) || c == '-' || c == '_' || c == '.';
	});
}

std::string format_pln(double amount)
{
	char buf[48];
	std::snprintf(buf, sizeof(buf), "%.2f", amount);
	return std::string(buf);
}

std::string strip_html_tags(const std::string &in)
{
	std::string out;
	out.reserve(in.size());
	for (size_t i = 0; i < in.size(); ++i) {
		if (in[i] == '<' && i + 1 < in.size()) {
			unsigned char next = (unsigned char)in[i + 1];
			if (std::isalpha(next) || next == '/' || next == '!' || next == '?') {
				size_t close = in.find('>', i + 1);
				if (close != std::string::npos) {
					out.push_back(' ');
					i = close;
					continue;
				}
			}
		}
		out.push_back(in[i]);
	}
	return out;
}

std::string clean_message(const std::string &raw)
{
	std::string out = strip_html_tags(raw);

	auto replace_all = [&](const std::string &from, const std::string &to) {
		size_t pos = 0;
		while ((pos = out.find(from, pos)) != std::string::npos) {
			out.replace(pos, from.size(), to);
			pos += to.size();
		}
	};
	replace_all("&lt;", "<");
	replace_all("&gt;", ">");
	replace_all("&quot;", "\"");
	replace_all("&#039;", "'");
	replace_all("&#39;", "'");
	replace_all("&amp;", "&");

	out = strip_html_tags(out);

	std::string collapsed;
	collapsed.reserve(out.size());
	bool prev_space = true;
	for (char ch : out) {
		if (std::isspace((unsigned char)ch)) {
			if (!prev_space) {
				collapsed.push_back(' ');
				prev_space = true;
			}
		} else {
			collapsed.push_back(ch);
			prev_space = false;
		}
	}
	if (!collapsed.empty() && collapsed.back() == ' ')
		collapsed.pop_back();
	return collapsed;
}

std::string url_encode(const std::string &s)
{
	std::string out;
	out.reserve(s.size());
	for (unsigned char c : s) {
		if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			out.push_back((char)c);
		} else {
			char buf[4];
			std::snprintf(buf, sizeof(buf), "%%%02X", c);
			out.append(buf);
		}
	}
	return out;
}

long long unix_millis()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		       std::chrono::system_clock::now().time_since_epoch())
		.count();
}

std::string extract_id_field(obs_data_t *obj, const char *key)
{
	obs_data_item_t *item = obs_data_item_byname(obj, key);
	if (!item)
		return {};
	std::string out;
	enum obs_data_type type = obs_data_item_gettype(item);
	if (type == OBS_DATA_STRING) {
		const char *s = obs_data_item_get_string(item);
		if (s)
			out = s;
	} else if (type == OBS_DATA_NUMBER) {
		enum obs_data_number_type num_type = obs_data_item_numtype(item);
		if (num_type == OBS_DATA_NUM_INT) {
			out = std::to_string(obs_data_item_get_int(item));
		} else if (num_type == OBS_DATA_NUM_DOUBLE) {
			double d = obs_data_item_get_double(item);
			if (std::isfinite(d))
				out = std::to_string((long long)std::llround(d));
		}
	}
	obs_data_item_release(&item);
	return out;
}

} // namespace

std::string protect_secret(const std::string &plain)
{
	if (plain.empty())
		return {};

	DATA_BLOB in_blob{};
	in_blob.pbData = (BYTE *)plain.data();
	in_blob.cbData = (DWORD)plain.size();

	DATA_BLOB out_blob{};
	if (!CryptProtectData(&in_blob, L"TipplyToStreamElementsJWT", nullptr, nullptr, nullptr,
			      CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
		return {};
	}

	DWORD b64_len = 0;
	CryptBinaryToStringA(out_blob.pbData, out_blob.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr,
			     &b64_len);
	std::string encoded;
	if (b64_len > 0) {
		encoded.resize(b64_len);
		if (CryptBinaryToStringA(out_blob.pbData, out_blob.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
					 encoded.data(), &b64_len)) {
			while (!encoded.empty() && encoded.back() == '\0')
				encoded.pop_back();
		} else {
			encoded.clear();
		}
	}
	LocalFree(out_blob.pbData);
	if (encoded.empty())
		return {};
	return std::string(kDpapiPrefix) + encoded;
}

std::string unprotect_secret(const std::string &stored)
{
	if (stored.empty())
		return {};
	const size_t prefix_len = std::strlen(kDpapiPrefix);
	if (stored.compare(0, prefix_len, kDpapiPrefix) != 0)
		return stored; // Legacy plaintext

	std::string b64 = stored.substr(prefix_len);
	DWORD bin_len = 0;
	if (!CryptStringToBinaryA(b64.c_str(), (DWORD)b64.size(), CRYPT_STRING_BASE64, nullptr, &bin_len, nullptr,
				  nullptr) ||
	    bin_len == 0) {
		return {};
	}

	std::vector<BYTE> cipher(bin_len);
	if (!CryptStringToBinaryA(b64.c_str(), (DWORD)b64.size(), CRYPT_STRING_BASE64, cipher.data(), &bin_len,
				  nullptr, nullptr)) {
		return {};
	}

	DATA_BLOB in_blob{};
	in_blob.pbData = cipher.data();
	in_blob.cbData = bin_len;

	DATA_BLOB out_blob{};
	if (!CryptUnprotectData(&in_blob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out_blob))
		return {};

	std::string plain((const char *)out_blob.pbData, out_blob.cbData);
	SecureZeroMemory(out_blob.pbData, out_blob.cbData);
	LocalFree(out_blob.pbData);
	return plain;
}

std::string parse_widget_id(const std::string &raw)
{
	std::string t = trim(raw);
	if (t.empty())
		return {};

	std::string without_query = t.substr(0, t.find_first_of("?#"));
	auto scheme = without_query.find("://");
	std::string path;
	if (scheme != std::string::npos) {
		std::string after = without_query.substr(scheme + 3);
		auto slash = after.find('/');
		if (slash != std::string::npos)
			path = after.substr(slash + 1);
	} else {
		path = without_query;
	}

	std::vector<std::string> parts;
	size_t pos = 0;
	while (pos < path.size()) {
		size_t next = path.find('/', pos);
		std::string seg = trim(next == std::string::npos ? path.substr(pos) : path.substr(pos, next - pos));
		if (!seg.empty())
			parts.push_back(seg);
		if (next == std::string::npos)
			break;
		pos = next + 1;
	}

	if (parts.empty())
		return {};

	if (scheme != std::string::npos && parts.size() >= 2) {
		bool all_type_chars = std::all_of(parts[0].begin(), parts[0].end(), [](unsigned char c) {
			return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
		});
		if (all_type_chars)
			return parts[1];
	}
	return parts.back();
}

TipplyBridge::TipplyBridge(BridgeCallbacks callbacks) : cb_(std::move(callbacks)) {}

TipplyBridge::~TipplyBridge()
{
	stop();
}

bool TipplyBridge::acquire_instance_mutex()
{
	if (instance_mutex_)
		return true;
	HANDLE h = CreateMutexW(nullptr, FALSE, kInstanceMutexName);
	if (!h)
		return true; // Fail open if OS refuses handle creation
	if (GetLastError() == ERROR_ALREADY_EXISTS) {
		CloseHandle(h);
		return false;
	}
	instance_mutex_ = h;
	return true;
}

void TipplyBridge::release_instance_mutex()
{
	if (instance_mutex_) {
		CloseHandle((HANDLE)instance_mutex_);
		instance_mutex_ = nullptr;
	}
}

void TipplyBridge::abort_requests(std::unordered_set<void *> &handle_set)
{
	std::lock_guard<std::mutex> lock(handle_mutex_);
	for (void *h : handle_set) {
		if (h)
			WinHttpCloseHandle((HINTERNET)h);
	}
	handle_set.clear();
}

void TipplyBridge::request_stop()
{
	{
		std::lock_guard<std::mutex> qlock(queue_mutex_);
		std::lock_guard<std::mutex> slock(stop_mutex_);
		stop_requested_.store(true);
	}
	abort_requests(active_requests_);
	stop_cv_.notify_all();
	queue_cv_.notify_all();
}

void TipplyBridge::signal_fatal_error(const std::string &status_text)
{
	request_stop();

	if (cb_.on_status)
		cb_.on_status(ConnectionState::Error, status_text);
	if (running_.exchange(false)) {
		release_instance_mutex();
		if (cb_.on_stopped)
			cb_.on_stopped();
	}
}

TipplyBridge::HttpResponse TipplyBridge::http_request(const std::wstring &host, const std::wstring &method,
						      const std::wstring &path, const std::wstring &headers,
						      const std::string &body, const std::atomic<bool> &abort_flag,
						      std::unordered_set<void *> &handle_set, void *existing_conn)
{
	HttpResponse res;
	if (host.empty() || path.empty()) {
		res.error = "Invalid URL parameters";
		return res;
	}

	HINTERNET session = nullptr;
	HINTERNET conn = (HINTERNET)existing_conn;
	bool owns_conn = false;

	if (!conn) {
		session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
				      WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session) {
			res.error = "WinHttpOpen failed";
			return res;
		}
		WinHttpSetTimeouts(session, kHttpResolveTimeoutMs, kHttpConnectTimeoutMs, kHttpSendTimeoutMs,
				   kHttpReceiveTimeoutMs);

		conn = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
		if (!conn) {
			res.error = "WinHttpConnect failed";
			WinHttpCloseHandle(session);
			return res;
		}
		owns_conn = true;
	}

	HINTERNET req = WinHttpOpenRequest(conn, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
					   WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
	if (!req) {
		res.error = "WinHttpOpenRequest failed";
		if (owns_conn) {
			WinHttpCloseHandle(conn);
			WinHttpCloseHandle(session);
		}
		return res;
	}

	{
		std::lock_guard<std::mutex> lock(handle_mutex_);
		if (abort_flag.load()) {
			WinHttpCloseHandle(req);
			if (owns_conn) {
				WinHttpCloseHandle(conn);
				WinHttpCloseHandle(session);
			}
			res.error = "Przerwano";
			return res;
		}
		handle_set.insert(req);
	}

	if (abort_flag.load()) {
		res.error = "Przerwano";
	} else {
		BOOL ok = WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
					     headers.empty() ? 0 : (DWORD)headers.size(),
					     body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
					     (DWORD)body.size(), (DWORD)body.size(), 0);
		if (!ok || !WinHttpReceiveResponse(req, nullptr)) {
			DWORD err = GetLastError();
			res.error = abort_flag.load() ? "Przerwano"
						      : ("HTTP request failed (" + std::to_string(err) + ")");
		} else {
			DWORD status = 0;
			DWORD status_sz = sizeof(status);
			WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					    WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz,
					    WINHTTP_NO_HEADER_INDEX);
			res.status = (int)status;

			DWORD avail = 0;
			while (!abort_flag.load() && WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
				if (res.body.size() + avail > kMaxHttpBodyBytes) {
					res.error = "Przekroczono limit rozmiaru odpowiedzi HTTP";
					break;
				}
				if (abort_flag.load())
					break;
				std::string chunk(avail, '\0');
				DWORD read = 0;
				if (WinHttpReadData(req, chunk.data(), avail, &read) && read > 0) {
					chunk.resize(read);
					res.body.append(chunk);
				} else {
					break;
				}
			}
		}
	}

	bool close_req = false;
	{
		std::lock_guard<std::mutex> lock(handle_mutex_);
		close_req = (handle_set.erase(req) > 0);
	}
	if (close_req)
		WinHttpCloseHandle(req);
	if (owns_conn) {
		WinHttpCloseHandle(conn);
		WinHttpCloseHandle(session);
	}
	return res;
}

int TipplyBridge::send_to_se(const std::string &channel, const std::string &jwt, const std::string &nick,
			     double amount_pln, const std::string &message, const std::string &email,
			     const std::string &tx_id, const std::atomic<bool> &abort_flag,
			     std::unordered_set<void *> &handle_set, void *existing_conn)
{
	obs_data_t *root = obs_data_create();
	obs_data_t *user = obs_data_create();
	obs_data_set_string(user, "username", nick.c_str());
	if (!email.empty())
		obs_data_set_string(user, "email", email.c_str());
	obs_data_set_obj(root, "user", user);
	obs_data_set_string(root, "provider", kSeProvider);
	obs_data_set_double(root, "amount", amount_pln);
	obs_data_set_string(root, "currency", kSeCurrency);
	obs_data_set_string(root, "message", message.c_str());
	obs_data_set_bool(root, "imported", true);
	obs_data_set_string(root, "transactionId", tx_id.c_str());

	const char *json_ptr = obs_data_get_json(root);
	std::string json_body = json_ptr ? json_ptr : "{}";
	obs_data_release(user);
	obs_data_release(root);

	std::wstring path = to_wide("/kappa/v2/tips/" + url_encode(channel));
	std::wstring headers = to_wide("Authorization: Bearer " + jwt + "\r\nContent-Type: application/json\r\n");
	if (path.empty() || headers.empty()) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Błąd kodowania żądania StreamElements.");
		return 0;
	}

	auto t0 = std::chrono::steady_clock::now();
	HttpResponse res =
		http_request(kSeHost, L"POST", path, headers, json_body, abort_flag, handle_set, existing_conn);
	auto elapsed_ms =
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

	if (!res.error.empty()) {
		if (!abort_flag.load() && cb_.on_log)
			cb_.on_log(LogTag::Err, "Błąd sieci SE: " + res.error);
		return 0;
	}
	if (res.status >= 200 && res.status < 300) {
		if (cb_.on_log) {
			cb_.on_log(LogTag::Se, "Przekazano do StreamElements (" + format_pln(amount_pln) + " zł, " +
							       std::to_string(elapsed_ms) + " ms)");
		}
		return res.status;
	}
	if (cb_.on_log)
		cb_.on_log(LogTag::Err, "Błąd StreamElements (" + std::to_string(res.status) + "): " + res.body);
	return res.status;
}

void TipplyBridge::start(const std::string &channel, const std::string &jwt, const std::string &tipply_raw)
{
	stop();

	std::string clean_ch = trim(channel);
	std::string clean_jwt = strip_bearer(jwt);
	std::string widget_id = parse_widget_id(tipply_raw);

	if (clean_ch.empty() || clean_jwt.empty() || widget_id.empty()) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Uzupełnij wszystkie pola.");
		if (cb_.on_stopped)
			cb_.on_stopped();
		return;
	}

	if (!is_valid_id_token(clean_ch, 128)) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Nieprawidłowy format StreamElements Account ID.");
		if (cb_.on_status)
			cb_.on_status(ConnectionState::Error, "Błędne ID");
		if (cb_.on_stopped)
			cb_.on_stopped();
		return;
	}

	if (!is_valid_jwt_token(clean_jwt)) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Nieprawidłowy format StreamElements JWT Token.");
		if (cb_.on_status)
			cb_.on_status(ConnectionState::Error, "Błędny JWT");
		if (cb_.on_stopped)
			cb_.on_stopped();
		return;
	}

	if (!is_valid_id_token(widget_id, 128)) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Nieprawidłowy link lub ID widgetu Tipply.");
		if (cb_.on_status)
			cb_.on_status(ConnectionState::Error, "Błędny link");
		if (cb_.on_stopped)
			cb_.on_stopped();
		return;
	}

	if (!acquire_instance_mutex()) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err,
				   "Most jest już uruchomiony w innej instancji OBS. Zatrzymano, aby uniknąć duplikatów.");
		if (cb_.on_status)
			cb_.on_status(ConnectionState::Error, "Duplikat OBS");
		if (cb_.on_stopped)
			cb_.on_stopped();
		return;
	}

	size_t dropped_from_prev = 0;
	{
		std::lock_guard<std::mutex> qlock(queue_mutex_);
		dropped_from_prev = se_queue_.size();
		se_queue_.clear();
		queued_ids_.clear();
	}
	if (dropped_from_prev > 0 && cb_.on_log) {
		cb_.on_log(LogTag::Sys, "Pominięto " + std::to_string(dropped_from_prev) +
						" niedostarczonych donejtów z poprzedniej sesji.");
	}

	stop_requested_.store(false);
	running_.store(true);
	se_worker_ = std::thread(&TipplyBridge::se_loop, this, clean_ch, clean_jwt);
	worker_ = std::thread(&TipplyBridge::run_loop, this, std::move(clean_ch), std::move(clean_jwt),
			      std::move(widget_id));
}

void TipplyBridge::stop_test()
{
	test_stop_requested_.store(true);
	abort_requests(active_test_requests_);
	if (test_worker_.joinable())
		test_worker_.join();
}

void TipplyBridge::stop()
{
	stop_test();
	request_stop();

	if (worker_.joinable())
		worker_.join();
	if (se_worker_.joinable())
		se_worker_.join();

	release_instance_mutex();

	if (running_.exchange(false)) {
		if (cb_.on_status)
			cb_.on_status(ConnectionState::Disconnected, "Rozłączono");
		if (cb_.on_log)
			cb_.on_log(LogTag::Sys, "Zatrzymano.");
	}
}

void TipplyBridge::send_test(const std::string &channel, const std::string &jwt, const std::string &nick,
			     double amount_pln, const std::string &msg)
{
	std::string clean_ch = trim(channel);
	std::string clean_jwt = strip_bearer(jwt);
	if (clean_ch.empty() || clean_jwt.empty()) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Uzupełnij dane StreamElements przed testem.");
		return;
	}
	if (!is_valid_id_token(clean_ch, 128) || !is_valid_jwt_token(clean_jwt)) {
		if (cb_.on_log)
			cb_.on_log(LogTag::Err, "Nieprawidłowe znaki w Account ID lub JWT.");
		return;
	}

	test_stop_requested_.store(true);
	abort_requests(active_test_requests_);
	if (test_worker_.joinable())
		test_worker_.join();
	test_stop_requested_.store(false);

	test_worker_ = std::thread([this, clean_ch, clean_jwt, nick, amount_pln, msg]() {
		if (cb_.on_log) {
			cb_.on_log(LogTag::Se,
				   "Wysyłanie testu: " + nick + " (" + format_pln(amount_pln) + " zł)...");
		}
		std::string tx_id = "test_" + std::to_string(unix_millis());
		int status = send_to_se(clean_ch, clean_jwt, nick, amount_pln, msg, "", tx_id, test_stop_requested_,
					active_test_requests_);
		if (status == 401 || status == 403) {
			if (!running_.load() && cb_.on_status)
				cb_.on_status(ConnectionState::Error, "Błąd JWT");
			if (cb_.on_log)
				cb_.on_log(LogTag::Err,
					   "Błąd autoryzacji StreamElements (401/403) - sprawdź JWT Token.");
		}
	});
}

void TipplyBridge::se_loop(std::string channel, std::string jwt)
{
	HINTERNET se_session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
					   WINHTTP_NO_PROXY_BYPASS, 0);
	if (se_session) {
		WinHttpSetTimeouts(se_session, kHttpResolveTimeoutMs, kHttpConnectTimeoutMs, kHttpSendTimeoutMs,
				   kHttpReceiveTimeoutMs);
	}
	HINTERNET se_conn =
		se_session ? WinHttpConnect(se_session, kSeHost, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;

	while (!stop_requested_.load()) {
		TipJob job;
		{
			std::unique_lock<std::mutex> qlock(queue_mutex_);
			queue_cv_.wait(qlock, [&] { return stop_requested_.load() || !se_queue_.empty(); });
			if (stop_requested_.load())
				break;
			job = std::move(se_queue_.front());
			se_queue_.pop_front();
		}

		int retry_ms = kBackoffInitialMs;
		int attempt = 0;
		bool delivered = false;
		bool drop_job = false;

		while (!stop_requested_.load()) {
			int status = send_to_se(channel, jwt, job.nick, job.amount_pln, job.message, job.email,
						job.tx_id, stop_requested_, active_requests_, se_conn);
			if (stop_requested_.load())
				break;

			if (status >= 200 && status < 300) {
				delivered = true;
				break;
			}
			if (status == 401 || status == 403) {
				if (cb_.on_log) {
					cb_.on_log(LogTag::Err,
						   "Błąd autoryzacji StreamElements (401/403) - sprawdź JWT Token.");
				}
				signal_fatal_error("Błąd JWT");
				return;
			}
			if (status >= 400 && status < 500 && status != 429) {
				if (cb_.on_log) {
					cb_.on_log(LogTag::Err,
						   "Odrzucono donejt przez SE (HTTP " + std::to_string(status) + ").");
				}
				drop_job = true;
				break;
			}

			if (++attempt >= kMaxSeRetries) {
				if (cb_.on_log) {
					cb_.on_log(LogTag::Err,
						   "Przekroczono limit prób wysyłki do SE (" +
							   std::to_string(kMaxSeRetries) + ") - pominięto donejt (" +
							   job.tx_id + ").");
				}
				drop_job = true;
				break;
			}

			if (cb_.on_log) {
				cb_.on_log(LogTag::Sys, "Ponowienie wysyłki do SE (" + std::to_string(attempt) + "/" +
								std::to_string(kMaxSeRetries) + ") za " +
								std::to_string(retry_ms / 1000) + " s...");
			}
			std::unique_lock<std::mutex> slock(stop_mutex_);
			stop_cv_.wait_for(slock, std::chrono::milliseconds(retry_ms),
					  [&] { return stop_requested_.load(); });
			retry_ms = (std::min)(retry_ms * 2, kBackoffMaxMs);
		}

		if (delivered) {
			{
				std::lock_guard<std::mutex> qlock(queue_mutex_);
				queued_ids_.erase(job.tx_id);
				if (processed_ids_.insert(job.tx_id).second) {
					processed_order_.push_back(job.tx_id);
					while (processed_order_.size() > kMaxProcessedIds) {
						processed_ids_.erase(processed_order_.front());
						processed_order_.pop_front();
					}
				}
			}
			if (cb_.on_donation)
				cb_.on_donation(job.nick, job.amount_pln, job.message);
		} else if (drop_job) {
			std::lock_guard<std::mutex> qlock(queue_mutex_);
			queued_ids_.erase(job.tx_id);
		}
	}

	if (se_conn)
		WinHttpCloseHandle(se_conn);
	if (se_session)
		WinHttpCloseHandle(se_session);
}

void TipplyBridge::handle_sse_alert(const std::string &json)
{
	obs_data_t *al = obs_data_create_from_json(json.c_str());
	if (!al)
		return;

	std::string pid = extract_id_field(al, "payment_id");
	std::string id = extract_id_field(al, "id");
	std::string tx_id = !pid.empty() ? pid : (!id.empty() ? id : ("tx_" + std::to_string(unix_millis())));
	double pln = obs_data_get_double(al, "amount") / 100.0;

	if (!std::isfinite(pln) || pln <= 0.0) {
		if (cb_.on_log) {
			cb_.on_log(LogTag::Err,
				   "Pominięto nieprawidłowy donejt (kwota <= 0 lub błędna, tx: " + tx_id + ").");
		}
		obs_data_release(al);
		return;
	}

	std::string nick = obs_data_get_string(al, "nickname");
	if (nick.empty())
		nick = kDefaultNick;
	std::string msg = clean_message(obs_data_get_string(al, "message"));
	std::string email = obs_data_get_string(al, "email");
	obs_data_release(al);

	bool should_enqueue = false;
	{
		std::lock_guard<std::mutex> qlock(queue_mutex_);
		if (processed_ids_.find(tx_id) == processed_ids_.end() && queued_ids_.insert(tx_id).second) {
			se_queue_.push_back(TipJob{nick, pln, msg, email, tx_id});
			should_enqueue = true;
		}
	}
	if (should_enqueue) {
		if (cb_.on_log) {
			cb_.on_log(LogTag::Tip,
				   "DONEJT: " + nick + " - " + format_pln(pln) + " zł (\"" + msg + "\")");
		}
		queue_cv_.notify_one();
	}
}

bool TipplyBridge::stream_sse(const std::string &ticket)
{
	HINTERNET session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
					WINHTTP_NO_PROXY_BYPASS, 0);
	if (session) {
		WinHttpSetTimeouts(session, kHttpResolveTimeoutMs, kHttpConnectTimeoutMs, kHttpSendTimeoutMs,
				   kSseReceiveTimeoutMs);
	}
	HINTERNET conn =
		session ? WinHttpConnect(session, kTipplyEventsHost, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
	std::wstring stream_path = to_wide("/stream?ticket=" + url_encode(ticket) + "&alerts=1");
	HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", stream_path.c_str(), nullptr, WINHTTP_NO_REFERER,
						  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
			     : nullptr;

	if (!req) {
		if (!stop_requested_.load() && cb_.on_log)
			cb_.on_log(LogTag::Err, "Błąd inicjalizacji SSE (WinHTTP " + std::to_string(GetLastError()) + ").");
		if (conn)
			WinHttpCloseHandle(conn);
		if (session)
			WinHttpCloseHandle(session);
		return false;
	}

	bool registered = false;
	{
		std::lock_guard<std::mutex> lock(handle_mutex_);
		if (!stop_requested_.load()) {
			active_requests_.insert(req);
			registered = true;
		}
	}
	if (!registered) {
		WinHttpCloseHandle(req);
		WinHttpCloseHandle(conn);
		WinHttpCloseHandle(session);
		return false;
	}

	bool was_online_long_enough = false;
	std::wstring sse_headers =
		L"Accept: text/event-stream\r\nCache-Control: no-cache\r\n"
		L"Origin: https://widgets.tipply.pl\r\nReferer: https://widgets.tipply.pl/\r\n";

	if (!stop_requested_.load()) {
		BOOL ok = WinHttpSendRequest(req, sse_headers.c_str(), (DWORD)sse_headers.size(),
					     WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
		if (!ok || !WinHttpReceiveResponse(req, nullptr)) {
			if (!stop_requested_.load() && cb_.on_log)
				cb_.on_log(LogTag::Err,
					   "Błąd strumienia SSE (WinHTTP " + std::to_string(GetLastError()) + ").");
		} else {
			DWORD status = 0;
			DWORD sz = sizeof(status);
			WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					    WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
			if (status < 200 || status >= 300) {
				if (!stop_requested_.load() && cb_.on_log)
					cb_.on_log(LogTag::Err, "Błąd strumienia SSE: HTTP " + std::to_string(status));
			} else {
				auto connected_at = std::chrono::steady_clock::now();
				if (cb_.on_status)
					cb_.on_status(ConnectionState::Online, "Połączono");
				if (cb_.on_log)
					cb_.on_log(LogTag::Tip, "Połączono z Tipply.");

				auto log_read_error = [&](DWORD err) {
					if (stop_requested_.load() || !cb_.on_log)
						return;
					if (err == ERROR_WINHTTP_TIMEOUT) {
						cb_.on_log(LogTag::Sys,
							   "Limit czasu bezczynności SSE — wznawianie połączenia...");
					} else {
						cb_.on_log(LogTag::Err,
							   "Przerwano odczyt SSE (WinHTTP " + std::to_string(err) + ").");
					}
				};

				std::string buf, ev_name, data_acc;
				bool discard_event = false;
				char chunk[4096];
				DWORD read = 0;

				while (!stop_requested_.load()) {
					DWORD avail = 0;
					if (!WinHttpQueryDataAvailable(req, &avail)) {
						log_read_error(GetLastError());
						break;
					}
					if (avail == 0 || stop_requested_.load())
						break;

					DWORD to_read = (std::min)(avail, (DWORD)sizeof(chunk));
					if (!WinHttpReadData(req, chunk, to_read, &read)) {
						log_read_error(GetLastError());
						break;
					}
					if (read == 0)
						break;

					if (buf.size() + read > kMaxSseBufferBytes) {
						if (cb_.on_log)
							cb_.on_log(LogTag::Err,
								   "Przekroczono limit bufora SSE - restart połączenia.");
						break;
					}
					buf.append(chunk, read);
					size_t pos = 0;
					while ((pos = buf.find('\n')) != std::string::npos) {
						std::string line = buf.substr(0, pos);
						buf.erase(0, pos + 1);
						if (!line.empty() && line.back() == '\r')
							line.pop_back();

						if (line.empty()) {
							if (!discard_event && !data_acc.empty() && ev_name == "alert")
								handle_sse_alert(data_acc);
							data_acc.clear();
							ev_name.clear();
							discard_event = false;
							continue;
						}
						if (line[0] == ':')
							continue;
						if (line.rfind("event:", 0) == 0) {
							ev_name = trim(line.substr(6));
						} else if (line.rfind("data:", 0) == 0) {
							if (discard_event)
								continue;
							std::string d = line.substr(5);
							if (!d.empty() && d[0] == ' ')
								d.erase(0, 1);
							if (data_acc.size() + d.size() + 1 > kMaxSseDataBytes) {
								if (cb_.on_log)
									cb_.on_log(LogTag::Err,
										   "Przekroczono limit danych zdarzenia SSE.");
								data_acc.clear();
								ev_name.clear();
								discard_event = true;
								continue;
							}
							if (!data_acc.empty())
								data_acc.push_back('\n');
							data_acc.append(d);
						}
					}
				}

				if (std::chrono::steady_clock::now() - connected_at >= kOnlineResetThreshold)
					was_online_long_enough = true;
			}
		}
	}

	bool close_req = false;
	{
		std::lock_guard<std::mutex> lock(handle_mutex_);
		close_req = (active_requests_.erase(req) > 0);
	}
	if (close_req)
		WinHttpCloseHandle(req);
	WinHttpCloseHandle(conn);
	WinHttpCloseHandle(session);
	return was_online_long_enough;
}

void TipplyBridge::run_loop(std::string channel, std::string jwt, std::string widget_id)
{
	int backoff_ms = kBackoffInitialMs;
	if (cb_.on_status)
		cb_.on_status(ConnectionState::Connecting, "Łączenie...");
	if (cb_.on_log)
		cb_.on_log(LogTag::Sys, "Łączenie z Tipply...");

	while (!stop_requested_.load()) {
		std::wstring ticket_path = to_wide("/api/widget/" + url_encode(widget_id) + "/stream-ticket");
		std::wstring ticket_headers =
			L"Accept: application/json\r\nContent-Type: application/json\r\n"
			L"Origin: https://widgets.tipply.pl\r\nReferer: https://widgets.tipply.pl/\r\n";

		HttpResponse t_res = http_request(kTipplyHost, L"POST", ticket_path, ticket_headers, "", stop_requested_,
						  active_requests_);
		if (stop_requested_.load())
			break;

		if (!t_res.error.empty()) {
			if (cb_.on_status)
				cb_.on_status(ConnectionState::Connecting, "Ponawianie...");
			if (cb_.on_log)
				cb_.on_log(LogTag::Err, "Błąd połączenia Tipply: " + t_res.error);
		} else if (t_res.status == 404) {
			if (cb_.on_log)
				cb_.on_log(LogTag::Err, "Nie znaleziono widgetu Tipply (404). Sprawdź link/ID.");
			signal_fatal_error("Błąd (404)");
			return;
		} else if (t_res.status < 200 || t_res.status >= 300) {
			if (cb_.on_status)
				cb_.on_status(ConnectionState::Connecting, "Ponawianie...");
			if (cb_.on_log)
				cb_.on_log(LogTag::Err, "Błąd połączenia Tipply: HTTP " + std::to_string(t_res.status));
		} else {
			obs_data_t *tdata = obs_data_create_from_json(t_res.body.c_str());
			std::string ticket = tdata ? obs_data_get_string(tdata, "ticket") : "";
			if (tdata)
				obs_data_release(tdata);

			if (ticket.empty()) {
				if (cb_.on_log)
					cb_.on_log(LogTag::Err, "Brak biletu w odpowiedzi Tipply.");
			} else {
				if (stream_sse(ticket))
					backoff_ms = kBackoffInitialMs;
				if (!stop_requested_.load()) {
					if (cb_.on_status)
						cb_.on_status(ConnectionState::Connecting, "Wznawianie...");
					if (cb_.on_log)
						cb_.on_log(LogTag::Sys, "Utracono połączenie, ponawianie...");
				}
			}
		}

		if (stop_requested_.load())
			break;

		std::unique_lock<std::mutex> slock(stop_mutex_);
		stop_cv_.wait_for(slock, std::chrono::milliseconds(backoff_ms),
				  [&] { return stop_requested_.load(); });
		backoff_ms = (std::min)(backoff_ms * 2, kBackoffMaxMs);
	}
}

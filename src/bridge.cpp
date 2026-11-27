#include "bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <obs.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <unordered_set>
#include <vector>

namespace {

std::wstring to_wide(const std::string &s)
{
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring out(len, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len);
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

std::string clean_message(const std::string &raw)
{
	std::string out;
	out.reserve(raw.size());
	bool in_tag = false;
	for (char ch : raw) {
		if (ch == '<') {
			in_tag = true;
		} else if (ch == '>') {
			in_tag = false;
			out.push_back(' ');
		} else if (!in_tag) {
			out.push_back(ch);
		}
	}

	auto replace_all = [&](const std::string &from, const std::string &to) {
		size_t pos = 0;
		while ((pos = out.find(from, pos)) != std::string::npos) {
			out.replace(pos, from.size(), to);
			pos += to.size();
		}
	};
	replace_all("&amp;", "&");
	replace_all("&lt;", "<");
	replace_all("&gt;", ">");
	replace_all("&quot;", "\"");
	replace_all("&#039;", "'");
	replace_all("&#39;", "'");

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

struct HttpResponse {
	int status = 0;
	std::string body;
	std::string error;
};

HttpResponse http_request(const std::wstring &host, const std::wstring &method, const std::wstring &path,
			  const std::wstring &headers, const std::string &body)
{
	HttpResponse res;
	HINTERNET session = WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
					WINHTTP_NO_PROXY_BYPASS, 0);
	if (!session) {
		res.error = "WinHttpOpen failed";
		return res;
	}
	WinHttpSetTimeouts(session, 10000, 15000, 15000, 15000);

	HINTERNET conn = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
	if (!conn) {
		res.error = "WinHttpConnect failed";
		WinHttpCloseHandle(session);
		return res;
	}

	HINTERNET req = WinHttpOpenRequest(conn, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
					   WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
	if (!req) {
		res.error = "WinHttpOpenRequest failed";
		WinHttpCloseHandle(conn);
		WinHttpCloseHandle(session);
		return res;
	}

	BOOL ok = WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
				     headers.empty() ? 0 : (DWORD)headers.size(),
				     body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(), (DWORD)body.size(),
				     (DWORD)body.size(), 0);
	if (!ok || !WinHttpReceiveResponse(req, nullptr)) {
		res.error = "HTTP request failed (" + std::to_string(GetLastError()) + ")";
		WinHttpCloseHandle(req);
		WinHttpCloseHandle(conn);
		WinHttpCloseHandle(session);
		return res;
	}

	DWORD status = 0;
	DWORD status_sz = sizeof(status);
	WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
			    &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
	res.status = (int)status;

	DWORD avail = 0;
	while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
		std::string chunk(avail, '\0');
		DWORD read = 0;
		if (WinHttpReadData(req, chunk.data(), avail, &read) && read > 0) {
			chunk.resize(read);
			res.body.append(chunk);
		} else {
			break;
		}
	}

	WinHttpCloseHandle(req);
	WinHttpCloseHandle(conn);
	WinHttpCloseHandle(session);
	return res;
}

void send_to_se(const BridgeCallbacks &cb, const std::string &channel, const std::string &jwt,
		const std::string &nick, double amount_pln, const std::string &message, const std::string &email,
		const std::string &tx_id)
{
	obs_data_t *root = obs_data_create();
	obs_data_t *user = obs_data_create();
	obs_data_set_string(user, "username", nick.c_str());
	if (!email.empty())
		obs_data_set_string(user, "email", email.c_str());
	obs_data_set_obj(root, "user", user);
	obs_data_set_string(root, "provider", "mvjlo");
	obs_data_set_double(root, "amount", amount_pln);
	obs_data_set_string(root, "currency", "PLN");
	obs_data_set_string(root, "message", message.c_str());
	obs_data_set_bool(root, "imported", true);
	obs_data_set_string(root, "transactionId", tx_id.c_str());

	const char *json_ptr = obs_data_get_json(root);
	std::string json_body = json_ptr ? json_ptr : "{}";
	obs_data_release(user);
	obs_data_release(root);

	std::wstring path = to_wide("/kappa/v2/tips/" + url_encode(channel));
	std::wstring headers = to_wide("Authorization: Bearer " + jwt + "\r\nContent-Type: application/json\r\n");

	HttpResponse res = http_request(L"api.streamelements.com", L"POST", path, headers, json_body);
	if (!res.error.empty()) {
		if (cb.on_log)
			cb.on_log(LogTag::Err, "Błąd sieci SE: " + res.error);
		return;
	}
	if (res.status >= 200 && res.status < 300) {
		char buf[64];
		std::snprintf(buf, sizeof(buf), "Przekazano do StreamElements (%.2f zł)", amount_pln);
		if (cb.on_log)
			cb.on_log(LogTag::Se, buf);
	} else {
		if (cb.on_log)
			cb.on_log(LogTag::Err,
				  "Błąd StreamElements (" + std::to_string(res.status) + "): " + res.body);
	}
}

} // namespace

std::string parse_widget_id(const std::string &raw)
{
	std::string t = trim(raw);
	if (t.empty())
		return {};

	std::string without_query = t.substr(0, t.find('?'));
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
	if (test_worker_.joinable())
		test_worker_.join();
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

	stop_requested_.store(false);
	running_.store(true);
	worker_ = std::thread(&TipplyBridge::run_loop, this, std::move(clean_ch), std::move(clean_jwt),
			      std::move(widget_id));
}

void TipplyBridge::stop()
{
	stop_requested_.store(true);
	{
		std::lock_guard<std::mutex> lock(handle_mutex_);
		if (active_request_) {
			WinHttpCloseHandle((HINTERNET)active_request_);
			active_request_ = nullptr;
		}
	}
	if (worker_.joinable())
		worker_.join();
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

	if (test_worker_.joinable())
		test_worker_.join();

	BridgeCallbacks cb = cb_;
	test_worker_ = std::thread([cb, clean_ch, clean_jwt, nick, amount_pln, msg]() {
		char buf[128];
		std::snprintf(buf, sizeof(buf), "Wysyłanie testu: %s (%.2f zł)...", nick.c_str(), amount_pln);
		if (cb.on_log)
			cb.on_log(LogTag::Se, buf);
		std::string tx_id = "test_" + std::to_string(unix_millis());
		send_to_se(cb, clean_ch, clean_jwt, nick, amount_pln, msg, "", tx_id);
	});
}

void TipplyBridge::run_loop(std::string channel, std::string jwt, std::string widget_id)
{
	std::unordered_set<std::string> processed;
	int backoff_ms = 1000;

	if (cb_.on_status)
		cb_.on_status(ConnectionState::Connecting, "Łączenie...");
	if (cb_.on_log)
		cb_.on_log(LogTag::Sys, "Łączenie z Tipply...");

	while (!stop_requested_.load()) {
		std::wstring ticket_path = to_wide("/api/widget/" + url_encode(widget_id) + "/stream-ticket");
		std::wstring ticket_headers =
			L"Accept: application/json\r\nContent-Type: application/json\r\n"
			L"Origin: https://widgets.tipply.pl\r\nReferer: https://widgets.tipply.pl/\r\n";

		HttpResponse t_res = http_request(L"tipply.pl", L"POST", ticket_path, ticket_headers, "");
		if (stop_requested_.load())
			break;

		if (!t_res.error.empty()) {
			if (cb_.on_status)
				cb_.on_status(ConnectionState::Connecting, "Ponawianie...");
			if (cb_.on_log)
				cb_.on_log(LogTag::Err, "Błąd połączenia Tipply: " + t_res.error);
		} else if (t_res.status == 404) {
			if (cb_.on_status)
				cb_.on_status(ConnectionState::Error, "Błąd (404)");
			if (cb_.on_log)
				cb_.on_log(LogTag::Err, "Nie znaleziono widgetu Tipply (404). Sprawdź link/ID.");
			running_.store(false);
			if (cb_.on_stopped)
				cb_.on_stopped();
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
				backoff_ms = 1000;
				HINTERNET session = WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
								WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
				HINTERNET conn = session ? WinHttpConnect(session, L"events.tipply.pl",
									  INTERNET_DEFAULT_HTTPS_PORT, 0)
							 : nullptr;
				std::wstring stream_path = to_wide("/stream?ticket=" + url_encode(ticket) + "&alerts=1");
				HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", stream_path.c_str(), nullptr,
									  WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
									  WINHTTP_FLAG_SECURE)
						     : nullptr;

				if (req) {
					{
						std::lock_guard<std::mutex> lock(handle_mutex_);
						active_request_ = req;
					}
					std::wstring sse_headers =
						L"Accept: text/event-stream\r\nCache-Control: no-cache\r\n"
						L"Origin: https://widgets.tipply.pl\r\nReferer: https://widgets.tipply.pl/\r\n";

					BOOL ok = WinHttpSendRequest(req, sse_headers.c_str(), (DWORD)sse_headers.size(),
								     WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
					if (ok && WinHttpReceiveResponse(req, nullptr)) {
						DWORD status = 0;
						DWORD sz = sizeof(status);
						WinHttpQueryHeaders(req,
								    WINHTTP_QUERY_STATUS_CODE |
									    WINHTTP_QUERY_FLAG_NUMBER,
								    WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
								    WINHTTP_NO_HEADER_INDEX);
						if (status >= 200 && status < 300) {
							if (cb_.on_status)
								cb_.on_status(ConnectionState::Online, "Połączono");
							if (cb_.on_log)
								cb_.on_log(LogTag::Tip, "Połączono z Tipply.");

							std::string buf;
							std::string ev_name;
							std::string data_acc;
							char chunk[4096];
							DWORD read = 0;

							while (!stop_requested_.load() &&
							       WinHttpReadData(req, chunk, sizeof(chunk), &read) &&
							       read > 0) {
								buf.append(chunk, read);
								size_t pos = 0;
								while ((pos = buf.find('\n')) != std::string::npos) {
									std::string line = buf.substr(0, pos);
									buf.erase(0, pos + 1);
									if (!line.empty() && line.back() == '\r')
										line.pop_back();

									if (line.empty()) {
										if (!data_acc.empty() &&
										    ev_name == "alert") {
											obs_data_t *al =
												obs_data_create_from_json(
													data_acc.c_str());
											if (al) {
												std::string pid =
													obs_data_get_string(
														al,
														"payment_id");
												std::string id =
													obs_data_get_string(
														al,
														"id");
												std::string tx_id =
													!pid.empty()
														? pid
													: !id.empty()
														? id
														: ("tx_" +
														   std::to_string(
															   unix_millis()));

												if (processed.size() >
												    5000)
													processed
														.clear();

												if (processed
													    .insert(tx_id)
													    .second) {
													double pln =
														obs_data_get_double(
															al,
															"amount") /
														100.0;
													if (pln > 0.0) {
														std::string nick =
															obs_data_get_string(
																al,
																"nickname");
														if (nick.empty())
															nick = "Anonim";
														std::string msg = clean_message(
															obs_data_get_string(
																al,
																"message"));
														std::string email =
															obs_data_get_string(
																al,
																"email");

														char lbuf[512];
														std::snprintf(
															lbuf,
															sizeof(lbuf),
															"DONEJT: %s - %.2f zł (\"%s\")",
															nick.c_str(),
															pln,
															msg.c_str());
														if (cb_.on_log)
															cb_.on_log(
																LogTag::Tip,
																lbuf);
														if (cb_.on_donation)
															cb_.on_donation(
																nick,
																pln,
																msg);
														send_to_se(
															cb_,
															channel,
															jwt,
															nick,
															pln,
															msg,
															email,
															tx_id);
													}
												}
												obs_data_release(al);
											}
										}
										data_acc.clear();
										ev_name.clear();
										continue;
									}
									if (line[0] == ':')
										continue;
									if (line.rfind("event:", 0) == 0) {
										ev_name = trim(line.substr(6));
									} else if (line.rfind("data:", 0) == 0) {
										std::string d = line.substr(5);
										if (!d.empty() && d[0] == ' ')
											d.erase(0, 1);
										if (!data_acc.empty())
											data_acc.push_back('\n');
										data_acc.append(d);
									}
								}
							}
						}
					}

					HINTERNET to_close = nullptr;
					{
						std::lock_guard<std::mutex> lock(handle_mutex_);
						to_close = (HINTERNET)active_request_;
						active_request_ = nullptr;
					}
					if (to_close)
						WinHttpCloseHandle(to_close);
				}
				if (conn)
					WinHttpCloseHandle(conn);
				if (session)
					WinHttpCloseHandle(session);

				if (!stop_requested_.load()) {
					if (cb_.on_status)
						cb_.on_status(ConnectionState::Connecting, "Wznawianie...");
					if (cb_.on_log)
						cb_.on_log(LogTag::Sys, "Utracono połączenie, ponawianie...");
				}
			}
		}

		for (int waited = 0; waited < backoff_ms && !stop_requested_.load(); waited += 100) {
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		backoff_ms = (std::min)(backoff_ms * 2, 30000);
	}
}

// VoxHack: Steam, through a helper program - see nhv_steam.h

#include "nhv_steam.h"
#include "log.h"

#ifdef _WIN32
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#endif

namespace nhv_steam
{

#ifdef _WIN32

static std::atomic<bool> s_active{false};
static HANDLE s_process = nullptr;
static HANDLE s_to = nullptr, s_from = nullptr; // the pipes' ends here
static std::thread s_writer, s_reader;
static std::mutex s_mutex;
static std::condition_variable s_more;
static std::string s_out; // (lines not written yet)
static bool s_last = false; // (no more lines: write what's left and stop)

static void write_loop()
{
	std::unique_lock<std::mutex> lock(s_mutex);
	while (true) {
		s_more.wait(lock, [] { return s_last || !s_out.empty(); });
		if (s_out.empty())
			break;
		std::string text;
		text.swap(s_out);
		lock.unlock();
		DWORD n;
		bool ok = WriteFile(s_to, text.data(), (DWORD)text.size(), &n, nullptr);
		lock.lock();
		if (!ok) {
			s_active = false;
			break;
		}
	}
	CloseHandle(s_to);
	s_to = nullptr;
}

static void heard(const std::string &line)
{
	if (line.compare(0, 7, "failed ") == 0) {
		// (Steam not running, not logged in, or the app unknown: played
		// without it)
		s_active = false;
		actionstream << "[nhv] Steam: not started: " << line.substr(7) << std::endl;
	} else if (line.compare(0, 6, "ready ") == 0) {
		actionstream << "[nhv] Steam: started, app " << line.substr(6) << std::endl;
	} else if (line.compare(0, 4, "set ") == 0 || line.compare(0, 7, "stored ") == 0) {
		actionstream << "[nhv] Steam: " << line << std::endl;
	} else {
		infostream << "[nhv] Steam: " << line << std::endl;
	}
}

static void read_loop()
{
	std::string text;
	char buf[1024];
	DWORD n;
	while (ReadFile(s_from, buf, sizeof(buf), &n, nullptr) && n) {
		text.append(buf, n);
		size_t e;
		while ((e = text.find('\n')) != std::string::npos) {
			heard(text.substr(0, e));
			text.erase(0, e + 1);
		}
	}
	s_active = false; // (it ended)
}

static bool send(std::string line)
{
	if (!s_active)
		return false;
	for (char &c : line) {
		if (c == '\n' || c == '\r')
			c = ' ';
	}
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		if (s_last || s_out.size() > 65536) // (a stuck helper: no pile without end)
			return false;
		s_out += line + "\n";
	}
	s_more.notify_one();
	return true;
}

// the helper, given only its own ends of the two pipes
static bool start(const std::wstring &dir, HANDLE in, HANDLE out)
{
	std::wstring exe = dir + L"voxhack_steam.exe";
	std::wstring cmd = L"\"" + exe + L"\"";
	HANDLE handles[2] = {in, out};
	SIZE_T size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
	std::vector<char> mem(size);
	auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(mem.data());
	if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size))
		return false;
	PROCESS_INFORMATION pi = {};
	STARTUPINFOEXW si = {};
	si.StartupInfo.cb = sizeof(si);
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	si.StartupInfo.hStdInput = in;
	si.StartupInfo.hStdOutput = out;
	si.lpAttributeList = attrs;
	bool ok = UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
				sizeof(handles), nullptr, nullptr)
			&& CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, TRUE,
				CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
				&si.StartupInfo, &pi);
	DeleteProcThreadAttributeList(attrs);
	if (!ok)
		return false;
	CloseHandle(pi.hThread);
	s_process = pi.hProcess;
	return true;
}

bool init()
{
	if (s_process)
		return s_active;
	wchar_t path[MAX_PATH];
	DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
	if (n == 0 || n >= MAX_PATH)
		return false;
	std::wstring dir(path, n);
	dir = dir.substr(0, dir.find_last_of(L"\\/") + 1) + L"steam\\";
	if (GetFileAttributesW((dir + L"voxhack_steam.exe").c_str()) == INVALID_FILE_ATTRIBUTES)
		return false; // (not the Steam build)
	SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
	HANDLE in = nullptr, out = nullptr;
	if (!CreatePipe(&in, &s_to, &sa, 65536))
		return false;
	if (!CreatePipe(&s_from, &out, &sa, 65536)) {
		CloseHandle(in);
		CloseHandle(s_to);
		s_to = nullptr;
		return false;
	}
	SetHandleInformation(s_to, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(s_from, HANDLE_FLAG_INHERIT, 0);
	bool ok = start(dir, in, out);
	DWORD err = GetLastError();
	CloseHandle(in);
	CloseHandle(out);
	if (!ok) {
		warningstream << "[nhv] Steam: couldn't start voxhack_steam.exe (" << err << ")"
			<< std::endl;
		CloseHandle(s_to);
		CloseHandle(s_from);
		s_to = s_from = nullptr;
		return false;
	}
	s_last = false;
	s_active = true;
	s_writer = std::thread(write_loop);
	s_reader = std::thread(read_loop);
	return true;
}

void shutdown()
{
	if (!s_process)
		return;
	send("quit");
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		s_last = true;
	}
	s_more.notify_one();
	if (WaitForSingleObject(s_process, 3000) != WAIT_OBJECT_0) {
		warningstream << "[nhv] Steam: the helper didn't end by itself" << std::endl;
		TerminateProcess(s_process, 1);
	}
	s_writer.join();
	s_reader.join();
	CloseHandle(s_from);
	CloseHandle(s_process);
	s_from = s_process = nullptr;
	s_active = false;
}

bool active()
{
	return s_active;
}

bool achieve(const std::string &name)
{
	return !name.empty() && name.find(' ') == std::string::npos && send("achieve " + name);
}

bool presence(const std::string &key, const std::string &value)
{
	if (key.empty() || key.find(' ') != std::string::npos)
		return false;
	return send("presence " + key + (value.empty() ? "" : " " + value));
}

void clear_presence()
{
	send("presence");
}

#else // not Windows: no Steam build (yet)

bool init() { return false; }
void shutdown() {}
bool active() { return false; }
bool achieve(const std::string &) { return false; }
bool presence(const std::string &, const std::string &) { return false; }
void clear_presence() {}

#endif

}

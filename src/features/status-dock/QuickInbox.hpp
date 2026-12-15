#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace paimon::statusdock {

struct ThreadItem {
    int id = 0;
    bool dm = false;
    std::string title;
    std::string age;
    std::string lastSender;
    int unread = 0;
    int members = 0;
};

struct NotifItem {
    int id = 0;
    std::string title;
    std::string body;
    std::string age;
    std::string username;
    bool fresh = false;
};

struct ChatLine {
    long long id = 0;
    int accountID = 0;
    std::string text;
    bool system = false;
};

class QuickInbox {
public:
    static QuickInbox& get();

    int addChangedListener(std::function<void()> listener);
    void removeChangedListener(int token);
    bool loggedIn() const;

    void refreshAll();
    void refreshThread(int threadID);
    void send(int threadID, std::string text);

    std::vector<ThreadItem> const& threads() const { return m_threads; }
    std::vector<NotifItem> const& notifications() const { return m_notifs; }
    std::vector<ChatLine> const& lines() const { return m_lines; }
    int openThread() const { return m_openThread; }
    bool loadingList() const { return m_loadingList; }
    bool loadingThread() const { return m_loadingThread; }
    bool sending() const { return m_sending; }
    std::string const& status() const { return m_status; }
    int unreadCount() const;

private:
    void emit();
    void setStatus(std::string text);

    std::vector<std::pair<int, std::function<void()>>> m_listeners;
    int m_nextListener = 1;
    std::vector<ThreadItem> m_threads;
    std::vector<NotifItem> m_notifs;
    std::vector<ChatLine> m_lines;
    int m_openThread = 0;
    int m_listGen = 0;
    int m_threadGen = 0;
    int m_sendGen = 0;
    bool m_loadingList = false;
    bool m_loadingThread = false;
    bool m_sending = false;
    std::string m_status;
};

} // namespace paimon::statusdock

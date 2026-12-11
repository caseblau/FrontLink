// "A newer FrontLink is out": at most once a day the menu program asks GitHub for the repository's latest release (in
// the background; 5 s at most) and the overlay says so when it is newer than this one. The answer is kept in
// users\frontlink_update.txt for a day, so the other programs the game starts ask nothing. GitHub sees the request
// (as for any download); [update] check = 0 in frontlink.ini: never asked.
#pragma once
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace fl {

// "v0.10.2" against "0.9": < 0, 0, > 0 by numbers (a leading v and anything after a '-' ignored)
int compare_versions(const std::string &a, const std::string &b);
// The "tag_name" of a GitHub release (JSON); empty when there is none.
std::string release_tag(const std::string &json);
// users\frontlink_update.txt ("<time> <tag>"): the tag, if it is less than max_age seconds old.
bool cached_tag(const std::string &text, time_t now, std::string &tag, double max_age = 86400);

// The game window's title while FrontLink stays out of an unsupported build: "<title> - FrontLink is off: ..." (and the
// notice of a newer FrontLink); the same again does not add twice. restore: the title without it (title: the current).
std::string unsupported_title(const std::string &title, const std::string &notice, bool restore = false,
                              const std::string &why = "this game build is not supported yet");

// A problem report to the developer's report server ([report] upload_url, https only): POSTed in a thread of its own;
// status() says how it went ("" while it is on its way).
class ReportUpload {
public:
    void start(const std::string &url, const std::string &version, std::vector<unsigned char> zip);
    std::string status() const;              // "sent (id ...)", "failed: ..." or ""
    bool busy() const;

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

class UpdateCheck {
public:
    // repo "owner/name"; nothing is asked when it is not set, or when the answer of the last day is kept.
    void start(const std::string &root, const std::string &repo, const std::string &version);
    // "FrontLink 0.2.0 is out - run FrontLinkSetup.exe to update", or empty
    std::string notice() const;

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;         // the request's thread keeps its own reference: it may outlive this
    std::string version_;
};

}  // namespace fl

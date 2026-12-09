// INI configuration: [section] key = value, ; or # comments. Section and key names are case-insensitive.
// Any value can be overridden from the environment as FL_<SECTION>_<KEY> (non-alphanumerics become '_'), which keeps the
// MiusPlayer habit of tuning by environment variable for tests, but with one documented file as the source of truth
// instead of dozens of undocumented MP_* variables.
#pragma once
#include "types.h"
#include <map>
#include <string>
#include <vector>

namespace fl {

class Config {
public:
    bool load_file(const char *path);
    void load_string(const char *text);
    void set(const std::string &section, const std::string &key, const std::string &value);

    // nullptr when neither the environment nor the file has it
    const std::string *find(const std::string &section, const std::string &key) const;
    std::string get_str(const std::string &section, const std::string &key, const std::string &def = "") const;
    i64 get_int(const std::string &section, const std::string &key, i64 def = 0) const;     // accepts 0x.. hex
    double get_float(const std::string &section, const std::string &key, double def = 0) const;
    bool get_bool(const std::string &section, const std::string &key, bool def = false) const;

    std::vector<std::string> sections(const std::string &prefix = "") const;
    const std::map<std::string, std::string> *entries(const std::string &section) const;

private:
    std::map<std::string, std::map<std::string, std::string>> data_;
    mutable std::string env_value_;
};

std::string lower(std::string s);
std::string trim(const std::string &s);
std::vector<std::string> split(const std::string &s, char sep);

}  // namespace fl

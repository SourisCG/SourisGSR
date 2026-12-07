#include "../include/Translation.hpp"
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#endif


namespace gsr {
    static void string_replace_characters(char *str, const char *characters_to_replace, char new_character) {
        for(; *str != '\0'; ++str) {
            for(const char *p = characters_to_replace; *p != '\0'; ++p) {
                if(*str == *p)
                    *str = new_character;
            }
        }
    }

    std::string Translation::get_system_language() {
        const char* env_vars[] = { "LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG" };
        for (const char* env_var : env_vars) {
            const char* lang = getenv(env_var);
            if (!lang || !lang[0])
                continue;

            std::string lang_str(lang);

            // Ignore non-language locales such as C/POSIX and fall back to the next variable
            if (lang_str == "C" || lang_str == "C.UTF-8" || lang_str == "POSIX")
                continue;

            string_replace_characters(lang_str.data(), "-", '_');

            size_t dot = lang_str.find('.');
            if (dot != std::string::npos) {
                return lang_str.substr(0, dot);
            }
            return lang_str;
        }

#ifdef _WIN32
        wchar_t locale_name[85]{};
        const int locale_length = GetUserDefaultLocaleName(locale_name, 85);
        if(locale_length > 0) {
            char locale_utf8[85 * 4]{};
            const int utf8_length = WideCharToMultiByte(CP_UTF8, 0, locale_name, locale_length - 1, locale_utf8, (int)sizeof(locale_utf8) - 1, nullptr, nullptr);
            if(utf8_length > 0) {
                std::string locale_str(locale_utf8, (size_t)utf8_length);
                if(locale_str != "C" && locale_str != "POSIX") {
                    string_replace_characters(locale_str.data(), "-", '_');
                    return locale_str;
                }
            }
        }
#endif

        return "en";
    }

    void Translation::process_escapes(std::string& str) {
        size_t pos = 0;
        while ((pos = str.find("\\n", pos)) != std::string::npos) {
            str.replace(pos, 2, "\n");
            pos += 1;
        }
    }

    bool Translation::is_language_supported(std::string_view lang) {
        if(lang == "en")
            return true;

        std::string paths[] = {
            std::string("translations/") + std::string(lang) + ".txt",
            std::string(this->translations_directory) + std::string(lang) + ".txt"
        };

        for (const auto& path : paths) {
            std::ifstream file(path);
            if (file.is_open()) {
                return true;
            }
        }

        return false;
    }

    const std::string& Translation::get_current_language() const {
        return current_language;
    }

    bool Translation::load_language(std::string_view lang) {
        translations.clear();

        const std::string system_language = get_system_language();
        if(lang.empty())
            lang = system_language;

        if (!is_language_supported(lang)) {
            // supports two symbols locale translation
            size_t underscore = lang.find('_');
            if (underscore != std::string::npos) {
                lang = lang.substr(0, underscore);
            }

            if (!is_language_supported(lang)) {
                fprintf(stderr, "Warning: language '%.*s' is not supported\n", (int)lang.size(), lang.data());
                return false;
            }
        }

        current_language = lang;

        if (lang == "en") {
            fprintf(stderr, "Info: Using language 'en'\n");
            return true; // english is the base
        }

        std::string paths[] = {
            std::string("translations/") + std::string(lang) + ".txt",
            std::string(this->translations_directory) + std::string(lang) + ".txt"
        };

        for (const auto& path : paths) {
            std::ifstream file(path);
            if (!file.is_open()) continue;

            std::string line;
            while (std::getline(file, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty() || line[0] == '#') continue;

                size_t eq_pos = line.find('=');
                if (eq_pos == std::string::npos) continue;

                std::string key = line.substr(0, eq_pos);
                std::string value = line.substr(eq_pos + 1);

                // Process escape sequences in both key and value
                process_escapes(key);
                process_escapes(value);

                translations[key] = value;
            }

            fprintf(stderr, "Info: Loaded translation file for '%.*s' from %s\n", (int)lang.size(), lang.data(), path.c_str());
            return true;
        }

        fprintf(stderr, "Warning: translation file for '%.*s' not found\n", (int)lang.size(), lang.data());
        return false;
    }

    Translation& Translation::instance() {
        static Translation tr;
        return tr;
    }

    void Translation::init(const char* translations_directory, const char* initial_language) {
        if(initial_language && initial_language[0] == '\0')
            initial_language = nullptr;

        this->translations_directory = translations_directory;

        load_language(initial_language == nullptr ? "" : initial_language);
    }

    enum class PluralRule {
        SIMPLE,
        EAST_SLAVIC_CROATIAN,
        POLISH,
        CZECH_SLOVAK,
        SLOVENIAN
    };

    static PluralRule get_plural_rule(const std::string &language) {
        if(language == "ru" || language == "uk" || language == "hr")
            return PluralRule::EAST_SLAVIC_CROATIAN;
        else if(language == "pl")
            return PluralRule::POLISH;
        else if(language == "cs" || language == "sk")
            return PluralRule::CZECH_SLOVAK;
        else if(language == "sl")
            return PluralRule::SLOVENIAN;
        else
            return PluralRule::SIMPLE;
    }

    static bool is_few_slavic(int number) {
        const int mod10 = number % 10;
        const int mod100 = number % 100;
        return mod10 >= 2 && mod10 <= 4 && !(mod100 >= 12 && mod100 <= 14);
    }

    static const char* get_plural_suffix(PluralRule rule, int number) {
        const int mod10 = number % 10;
        const int mod100 = number % 100;
        switch(rule) {
            case PluralRule::SIMPLE:
                return "";
            case PluralRule::EAST_SLAVIC_CROATIAN:
                if(mod10 == 1 && mod100 != 11)
                    return "_one";
                return is_few_slavic(number) ? "_few" : "_many";
            case PluralRule::POLISH:
                if(number == 1)
                    return "_one";
                return is_few_slavic(number) ? "_few" : "_many";
            case PluralRule::CZECH_SLOVAK:
                if(number == 1)
                    return "_one";
                return number >= 2 && number <= 4 ? "_few" : "_many";
            case PluralRule::SLOVENIAN:
                if(mod100 == 1)
                    return "_one";
                if(mod100 == 2)
                    return "_two";
                return mod100 == 3 || mod100 == 4 ? "_few" : "_many";
        }
        return "";
    }

    bool Translation::plural_numbers_are_complex() {
        return get_plural_rule(current_language) != PluralRule::SIMPLE;
    }

    std::string Translation::get_complex_plural_number_key(const char* key, int number) {
        return std::string(key) + get_plural_suffix(get_plural_rule(current_language), number);
    }

    const char* Translation::translate(const char* key) {
        auto it = translations.find(key);
        if (it != translations.end()) {
            return it->second.c_str();
        }
#ifndef DNDEBUG
        if(current_language != "en")
            fprintf(stderr, "Warning: translation key '%s' not found\n", key);
#endif
        return key; // falling back if nothing found
    }
}

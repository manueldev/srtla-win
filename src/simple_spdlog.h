#ifndef SIMPLE_LOG_H
#define SIMPLE_LOG_H

#include <iostream>
#include <string>

// Simple replacement for spdlog when SPDLOG_DISABLED is defined
namespace spdlog {
    namespace level {
        enum level_enum {
            trace = 0,
            debug = 1,
            info = 2,
            warn = 3,
            err = 4,
            critical = 5
        };
    }
    
    // Global variable to track current logging level
    static level::level_enum current_level = level::info;
    
    class logger {
    public:
        template<typename... Args>
        static void info(const std::string& format, Args... args) {
            std::cout << "[INFO] ";
            printf_like(format.c_str(), args...);
            std::cout << std::endl;
        }
        
        template<typename... Args>
        static void error(const std::string& format, Args... args) {
            std::cerr << "[ERROR] ";
            printf_like(format.c_str(), args...);
            std::cerr << std::endl;
        }
        
        template<typename... Args>
        static void critical(const std::string& format, Args... args) {
            std::cerr << "[CRITICAL] ";
            printf_like(format.c_str(), args...);
            std::cerr << std::endl;
        }
        
        template<typename... Args>
        static void debug(const std::string& format, Args... args) {
            if (current_level <= level::debug) {
                std::cout << "[DEBUG] ";
                printf_like(format.c_str(), args...);
                std::cout << std::endl;
            }
        }
        
        template<typename... Args>
        static void warn(const std::string& format, Args... args) {
            std::cout << "[WARN] ";
            printf_like(format.c_str(), args...);
            std::cout << std::endl;
        }
        
    private:
        template<typename... Args>
        static void printf_like(const char* format, Args... args) {
            // Use snprintf first to check if formatting succeeds
            char buffer[1024];
            int result = snprintf(buffer, sizeof(buffer), format, args...);
            if (result > 0 && result < sizeof(buffer)) {
                printf("%s", buffer);
            } else {
                printf("(formatting error)");
            }
        }
        
        static void printf_like(const char* format) {
            printf("%s", format);
        }
    };
    
    template<typename... Args>
    void info(const std::string& format, Args... args) {
        logger::info(format, args...);
    }
    
    template<typename... Args>
    void error(const std::string& format, Args... args) {
        logger::error(format, args...);
    }
    
    template<typename... Args>
    void critical(const std::string& format, Args... args) {
        logger::critical(format, args...);
    }
    
    template<typename... Args>
    void debug(const std::string& format, Args... args) {
        if (current_level <= level::debug) {
            logger::debug(format, args...);
        }
    }
    
    template<typename... Args>
    void warn(const std::string& format, Args... args) {
        logger::warn(format, args...);
    }
    
    void set_level(level::level_enum level) {
        current_level = level;
    }
}

#endif // SIMPLE_LOG_H
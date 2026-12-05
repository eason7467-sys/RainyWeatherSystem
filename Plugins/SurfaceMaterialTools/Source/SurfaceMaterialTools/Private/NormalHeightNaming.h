#pragma once

#include <string>

namespace TANormalHeight
{
inline std::string HeightAssetName(const std::string& sourceName)
{
    // Match a complete texture-role token so words such as "north" stay intact.
    size_t roleStart = std::string::npos;
    size_t roleLength = 0;
    size_t tokenStart = 0;
    while (tokenStart < sourceName.size())
    {
        const size_t tokenEnd = sourceName.find_first_of("_-", tokenStart);
        const size_t length = (tokenEnd == std::string::npos ? sourceName.size() : tokenEnd) - tokenStart;
        std::string token = sourceName.substr(tokenStart, length);
        for (char& character : token)
        {
            if (character >= 'A' && character <= 'Z')
            {
                character = char(character - 'A' + 'a');
            }
        }
        if (token == "nor" || token == "normal" || token == "norm")
        {
            roleStart = tokenStart;
            roleLength = length;
        }
        if (tokenEnd == std::string::npos)
        {
            break;
        }
        tokenStart = tokenEnd + 1;
    }

    if (roleStart == std::string::npos)
    {
        return sourceName + "_disp";
    }

    const std::string role = sourceName.substr(roleStart, roleLength);
    bool uppercase = true;
    for (const char character : role)
    {
        uppercase = uppercase && character >= 'A' && character <= 'Z';
    }
    const std::string replacement = uppercase ? "DISP" : (role.front() >= 'A' && role.front() <= 'Z' ? "Disp" : "disp");
    std::string result = sourceName;
    result.replace(roleStart, roleLength, replacement);
    return result;
}
}

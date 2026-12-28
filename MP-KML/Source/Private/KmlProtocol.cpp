#include "KmlProtocol.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{
    bool IsSpace(char ch)
    {
        return std::isspace(static_cast<unsigned char>(ch)) != 0;
    }

    bool IsDigit(char ch)
    {
        return std::isdigit(static_cast<unsigned char>(ch)) != 0;
    }

    std::string TrimCopy(const std::string& value)
    {
        size_t begin = 0;
        size_t end = value.size();
        while (begin < end && IsSpace(value[begin]))
        {
            ++begin;
        }
        while (end > begin && IsSpace(value[end - 1]))
        {
            --end;
        }
        return value.substr(begin, end - begin);
    }

    std::string ToUpperAscii(const std::string& value)
    {
        std::string result = value;
        for (char& ch : result)
        {
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        return result;
    }

    double Pow10(int exponent)
    {
        double value = 1.0;
        for (int index = 0; index < exponent; ++index)
        {
            value *= 10.0;
        }
        return value;
    }

    long long SafeScale(double value, int decimals)
    {
        if (!std::isfinite(value))
        {
            value = 0.0;
        }

        // 运动工程量远小于此; 上限只用于防止异常输入造成 long long 溢出。
        const double kLimit = 1.0e9;
        if (value > kLimit)
        {
            value = kLimit;
        }
        if (value < -kLimit)
        {
            value = -kLimit;
        }

        static const long long kScales[] = { 1LL, 10LL, 100LL, 1000LL, 10000LL, 100000LL, 1000000LL };
        int clampedDecimals = decimals;
        if (clampedDecimals < 0)
        {
            clampedDecimals = 0;
        }
        if (clampedDecimals > 6)
        {
            clampedDecimals = 6;
        }

        return static_cast<long long>(std::llround(value * static_cast<double>(kScales[clampedDecimals])));
    }
}

namespace kml
{
    std::string FormatFixed(double value, int decimals)
    {
        int clampedDecimals = decimals;
        if (clampedDecimals < 0)
        {
            clampedDecimals = 0;
        }
        if (clampedDecimals > 6)
        {
            clampedDecimals = 6;
        }

        const long long units = SafeScale(value, clampedDecimals);
        const bool negative = units < 0;
        unsigned long long magnitude = 0;
        if (negative)
        {
            // 先 +1 再取反, 避免 LLONG_MIN 的未定义行为。
            magnitude = static_cast<unsigned long long>(-(units + 1)) + 1ULL;
        }
        else
        {
            magnitude = static_cast<unsigned long long>(units);
        }

        std::string digits = std::to_string(magnitude);
        if (clampedDecimals > 0)
        {
            const size_t required = static_cast<size_t>(clampedDecimals) + 1;
            if (digits.size() < required)
            {
                digits.insert(0, required - digits.size(), '0');
            }
            digits.insert(digits.size() - static_cast<size_t>(clampedDecimals), 1, '.');
        }

        // magnitude == 0 时不输出负号, 保证不会出现 "-0.00"。
        if (negative)
        {
            digits.insert(digits.begin(), '-');
        }
        return digits;
    }

    std::string FormatPoseFrame(const PoseCommand& command)
    {
        std::string frame;
        frame.reserve(40);
        frame += ":A0,";
        frame += FormatFixed(command.pitchDeg, 2);
        frame += ',';
        frame += FormatFixed(command.rollDeg, 2);
        frame += ',';
        frame += FormatFixed(command.zMm, 1);
        frame += "\r\n";
        return frame;
    }

    std::string FormatPositionFrame(const double heightMm[3])
    {
        std::string frame;
        frame.reserve(40);
        frame += ":A1,";
        frame += FormatFixed(heightMm[0], 1);
        frame += ',';
        frame += FormatFixed(heightMm[1], 1);
        frame += ',';
        frame += FormatFixed(heightMm[2], 1);
        frame += "\r\n";
        return frame;
    }

    bool TryParseDecimal(const std::string& token, double* value)
    {
        if (!value)
        {
            return false;
        }

        size_t begin = 0;
        size_t end = token.size();
        while (begin < end && IsSpace(token[begin]))
        {
            ++begin;
        }
        while (end > begin && IsSpace(token[end - 1]))
        {
            --end;
        }

        if (begin >= end)
        {
            return false;
        }

        bool negative = false;
        if (token[begin] == '-')
        {
            negative = true;
            ++begin;
        }
        else if (token[begin] == '+')
        {
            // 协议明确不允许 +2.00。
            return false;
        }

        unsigned long long integerPart = 0;
        bool hasIntegerDigit = false;
        while (begin < end && IsDigit(token[begin]))
        {
            hasIntegerDigit = true;
            if (integerPart < 1000000000ULL)
            {
                integerPart = integerPart * 10ULL + static_cast<unsigned long long>(token[begin] - '0');
            }
            ++begin;
        }

        double fraction = 0.0;
        int fractionDigits = 0;
        bool hasFractionDigit = false;
        if (begin < end && token[begin] == '.')
        {
            ++begin;
            while (begin < end && IsDigit(token[begin]))
            {
                hasFractionDigit = true;
                if (fractionDigits < 9)
                {
                    fraction = fraction * 10.0 + static_cast<double>(token[begin] - '0');
                    ++fractionDigits;
                }
                ++begin;
            }
            if (!hasFractionDigit)
            {
                return false;
            }
        }

        if (begin != end)
        {
            // 还有剩余字符: 指数、单位符号、第二个小数点等一律拒绝。
            return false;
        }

        if (!hasIntegerDigit && !hasFractionDigit)
        {
            return false;
        }

        double result = static_cast<double>(integerPart);
        if (fractionDigits > 0)
        {
            result += fraction / Pow10(fractionDigits);
        }
        *value = negative ? -result : result;
        return true;
    }

    bool TryParseFeedbackLine(const std::string& line, CylinderFeedback* feedback, std::string* error)
    {
        if (error)
        {
            error->clear();
        }

        const std::string trimmed = TrimCopy(line);
        if (trimmed.empty())
        {
            if (error) *error = "empty line";
            return false;
        }
        if (trimmed[0] != ':')
        {
            if (error) *error = "line does not start with ':'";
            return false;
        }

        std::vector<std::string> fields;
        size_t start = 1;
        while (true)
        {
            const size_t comma = trimmed.find(',', start);
            if (comma == std::string::npos)
            {
                fields.push_back(trimmed.substr(start));
                break;
            }
            fields.push_back(trimmed.substr(start, comma - start));
            start = comma + 1;
        }

        if (fields.size() != 4)
        {
            if (error) *error = "B0 requires exactly 3 parameters";
            return false;
        }

        if (ToUpperAscii(TrimCopy(fields[0])) != "B0")
        {
            if (error) *error = "not a B0 frame";
            return false;
        }

        if (!feedback)
        {
            if (error) *error = "null feedback output";
            return false;
        }

        for (int index = 0; index < 3; ++index)
        {
            if (!TryParseDecimal(fields[static_cast<size_t>(index) + 1], &feedback->heightMm[index]))
            {
                if (error) *error = "invalid decimal parameter";
                return false;
            }
        }

        return true;
    }
}

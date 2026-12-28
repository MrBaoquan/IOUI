/**
 * 科美伦三自由度平台文本协议编解码。
 *
 * 协议要点 (见 docs/MP-KML-Protocol.md):
 *   :A0,<P>,<R>,<Z>\r\n   P/R 固定 2 位小数, Z 1 位小数
 *   :A1,<h1>,<h2>,<h3>\r\n 三缸位置, 1 位小数
 *   :B0,<h1>,<h2>,<h3>\r\n 平台回报, 兼容整数写法
 *   帧长 <= 64 字节
 *
 * 这里刻意不使用 printf/strtod:
 *   - printf 的 "%.2f" 依赖 locale, 某些系统会把小数点写成逗号;
 *   - strtod 同样依赖 locale, "50.2" 在非 C locale 下可能被解析成 50.
 * 因此格式化走整数定点, 解析走严格的手写十进制解析。
 */
#pragma once

#include <string>

namespace kml
{
    struct PoseCommand
    {
        double pitchDeg = 0.0;
        double rollDeg = 0.0;
        double zMm = 0.0;
    };

    struct CylinderFeedback
    {
        double heightMm[3] = { 0.0, 0.0, 0.0 };
    };

    /** 把数值格式化为固定小数位, 四舍五入（远离零）, 永不输出 -0.00。 */
    std::string FormatFixed(double value, int decimals);

    /** 生成 A0 姿态帧, 含 \r\n。 */
    std::string FormatPoseFrame(const PoseCommand& command);

    /** 生成 A1 三缸位置帧, 含 \r\n。 */
    std::string FormatPositionFrame(const double heightMm[3]);

    /** 解析一行 B0 回报。line 可带 \r\n 或裸行; 成功时填充 feedback。 */
    bool TryParseFeedbackLine(const std::string& line, CylinderFeedback* feedback, std::string* error);

    /** 严格十进制解析: 允许 -、数字、单个小数点; 拒绝 +、指数、空格以外的杂字符。 */
    bool TryParseDecimal(const std::string& token, double* value);
}

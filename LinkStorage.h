#pragma once

#include "LinkTypes.h"

#include <string>
#include <vector>

namespace file_link
{
/**
 * @brief 使用 CJson_cJSON 持久化链接历史记录。
 */
class LinkStorage
{
public:
    /**
     * @brief 获取用户本地应用数据目录中的历史文件路径。
     * @return 链接历史 JSON 的完整路径；无法定位时返回空字符串。
     */
    static std::wstring GetDefaultStoragePath();

    /**
     * @brief 从 JSON 文件读取路径设置和全部记录。
     * @param records 接收读取成功的记录，读取失败时保持清空。
     * @param settings 接收路径设置；设置节点缺失时保持为空。
     * @param error 接收错误说明；文件尚不存在不视为错误。
     * @return 读取成功或文件不存在时返回 true。
     */
    bool Load(std::vector<LinkRecord>& records, LinkSettings& settings, std::wstring& error) const;

    /**
     * @brief 原子写入路径设置和全部记录到 JSON 文件。
     * @param records 要保存的记录。
     * @param settings 要保存的路径设置。
     * @param error 接收保存失败说明。
     * @return 文件替换成功时返回 true。
     */
    bool Save(const std::vector<LinkRecord>& records, const LinkSettings& settings, std::wstring& error) const;
};
}

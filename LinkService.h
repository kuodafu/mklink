#pragma once

#include "LinkTypes.h"

#include <string>

namespace file_link
{
/**
 * @brief 文件系统操作的执行结果。
 */
struct LinkOperationResult
{
    bool success{};
    LinkType type{ LinkType::Directory };
    std::wstring message;
};

/**
 * @brief 路径占用检查的执行结果。
 */
struct PathUsageCheckResult
{
    bool success{};
    bool inUse{};
    std::wstring message;
};

/**
 * @brief 创建符号链接及安全移动数据的服务。
 */
class LinkService
{
public:
    /**
     * @brief 在 linkPath 创建指向 targetPath 的文件或目录符号链接。
     * @param linkPath 程序继续访问的链接路径，必须不存在。
     * @param targetPath 已存在的实际存储路径。
     * @return 成功时返回链接类型；失败时返回可直接展示的错误原因。
     */
    static LinkOperationResult CreateLink(const std::wstring& linkPath, const std::wstring& targetPath);

    /**
     * @brief 把现有数据移动到 targetPath，再在原路径创建符号链接。
     * @param linkPath 当前实际数据所在路径，完成后会变为链接路径。
     * @param targetPath 数据要迁入的空目标路径。
     * @return 成功时源路径已替换为链接；失败时尽力回滚数据移动并返回原因。
     */
    static LinkOperationResult MoveDataAndCreateLink(const std::wstring& linkPath, const std::wstring& targetPath);

    /**
     * @brief 递归检查文件或目录中是否存在会阻止移动的占用。
     * @param path 要检查的文件或目录路径。
     * @return success 表示检查是否完整执行，inUse 表示当前是否发现占用，message 可直接展示。
     */
    static PathUsageCheckResult CheckPathUsage(const std::wstring& path);

    /**
     * @brief 判断路径是否存在且为目录。
     * @param path 要检查的路径。
     * @return 路径存在且具有目录属性时返回 true。
     */
    static bool IsDirectory(const std::wstring& path);

    /**
     * @brief 将相对路径转换为规范化的绝对 Windows 路径。
     * @param path 用户输入的路径。
     * @return 成功时返回绝对路径；无法解析时返回原始路径。
     */
    static std::wstring NormalizePath(const std::wstring& path);

    /**
     * @brief 将 Win32 错误码格式化为可读文本。
     * @param error Win32 错误码。
     * @return 带错误码与系统描述的文本。
     */
    static std::wstring FormatWindowsError(unsigned long error);

private:
    /**
     * @brief 校验创建链接的两条路径与目标对象类型。
     * @param linkPath 规范化后的链接路径。
     * @param targetPath 规范化后的目标路径。
     * @param type 接收目标对象类型。
     * @param error 接收校验失败说明。
     * @return 参数可以安全用于创建链接时返回 true。
     */
    static bool ValidateCreateRequest(const std::wstring& linkPath, const std::wstring& targetPath,
        LinkType& type, std::wstring& error);

    /**
     * @brief 将 source 移动到 target，目录跨卷时复制并在确认后删除源数据。
     * @param source 已存在的数据路径。
     * @param target 不存在的目标路径。
     * @param isDirectory source 是否为目录。
     * @param error 接收失败说明。
     * @return 移动成功时返回 true。
     */
    static bool MoveExistingPath(const std::wstring& source, const std::wstring& target,
        bool isDirectory, std::wstring& error);
};
}

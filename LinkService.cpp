#include "LinkService.h"

#include <windows.h>
#include <restartmanager.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace file_link
{
namespace
{
/**
 * @brief 查询路径属性并保留系统错误码。
 * @param path 要查询的路径。
 * @param attributes 接收文件属性。
 * @param error 接收失败时的 Win32 错误码。
 * @return 查询成功时返回 true。
 */
bool TryGetAttributes(const std::wstring& path, DWORD& attributes, DWORD& error)
{
    attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES)
    {
        error = ERROR_SUCCESS;
        return true;
    }
    error = GetLastError();
    return false;
}

/**
 * @brief 判断 child 是否位于 parent 内部，二者必须是绝对规范化路径。
 * @param parent 可能的父路径。
 * @param child 要判断的路径。
 * @return child 是 parent 本身或后代时返回 true。
 */
bool IsSameOrChildPath(const std::wstring& parent, const std::wstring& child)
{
    std::filesystem::path parentPath(parent);
    std::filesystem::path childPath(child);
    auto parentIt = parentPath.begin();
    auto childIt = childPath.begin();
    for (; parentIt != parentPath.end() && childIt != childPath.end(); ++parentIt, ++childIt)
    {
        if (CompareStringOrdinal(parentIt->c_str(), -1, childIt->c_str(), -1, TRUE) != CSTR_EQUAL)
        {
            return false;
        }
    }
    return parentIt == parentPath.end();
}

/**
 * @brief 确保目标路径的父目录存在。
 * @param path 即将创建的目标路径。
 * @param error 接收失败说明。
 * @return 父目录已存在或创建成功时返回 true。
 */
bool EnsureParentDirectory(const std::wstring& path, std::wstring& error)
{
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            const std::string detail = ec.message();
            error = L"无法创建目标父目录：" + std::wstring(detail.begin(), detail.end());
            return false;
        }
    }
    return true;
}

/**
 * @brief 判断路径是否为可导致扫描或移动语义不明确的重解析点。
 * @param attributes 路径属性。
 * @return 属性包含 FILE_ATTRIBUTE_REPARSE_POINT 时返回 true。
 */
bool IsReparsePoint(DWORD attributes)
{
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

/**
 * @brief 保存一个确认存在删除共享冲突的路径。
 */
struct OccupiedPath
{
    std::wstring path;
    bool isDirectory{};
};

/**
 * @brief 通过申请 DELETE 访问权验证现有句柄是否允许移动路径。
 * @param path 要验证的路径。
 * @param attributes 已读取的文件属性。
 * @param occupied 接收路径是否因共享冲突而被占用。
 * @param error 接收检查本身失败时的 Win32 错误码。
 * @return 已得出明确的占用或未占用结论时返回 true。
 */
bool ProbeMoveSharing(const std::wstring& path, DWORD attributes, bool& occupied, DWORD& error)
{
    DWORD flags = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? FILE_FLAG_BACKUP_SEMANTICS : 0;
    if (IsReparsePoint(attributes))
    {
        // 检查重解析点本身，避免跟随链接后把目标对象的状态误当成链接状态。
        flags |= FILE_FLAG_OPEN_REPARSE_POINT;
    }

    const HANDLE handle = CreateFileW(path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, flags, nullptr);
    if (handle != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle);
        occupied = false;
        error = ERROR_SUCCESS;
        return true;
    }

    error = GetLastError();
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
    {
        occupied = true;
        return true;
    }
    occupied = false;
    return false;
}

/**
 * @brief 检查单个路径并在发现共享冲突时保存路径信息。
 * @param path 要检查的路径。
 * @param occupiedPaths 接收被占用的路径。
 * @param error 接收检查失败时的 Win32 错误码。
 * @return 成功判断该路径状态时返回 true。
 */
bool InspectPathUsage(const std::wstring& path, std::vector<OccupiedPath>& occupiedPaths, DWORD& error)
{
    DWORD attributes{};
    if (!TryGetAttributes(path, attributes, error))
    {
        return false;
    }

    bool occupied{};
    if (!ProbeMoveSharing(path, attributes, occupied, error))
    {
        return false;
    }
    if (occupied)
    {
        occupiedPaths.push_back({ path, (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 });
    }
    return true;
}

/**
 * @brief 管理 Restart Manager 会话句柄并确保所有返回路径都结束会话。
 */
class RestartManagerSession
{
public:
    RestartManagerSession() = default;
    RestartManagerSession(const RestartManagerSession&) = delete;
    RestartManagerSession& operator=(const RestartManagerSession&) = delete;

    /** @brief 结束已启动的 Restart Manager 会话。 */
    ~RestartManagerSession()
    {
        if (m_started)
        {
            RmEndSession(m_handle);
        }
    }

    /**
     * @brief 启动 Restart Manager 会话。
     * @return ERROR_SUCCESS 或 Restart Manager 返回的 Win32 错误码。
     */
    DWORD Start()
    {
        WCHAR sessionKey[CCH_RM_SESSION_KEY + 1]{};
        const DWORD result = RmStartSession(&m_handle, 0, sessionKey);
        m_started = result == ERROR_SUCCESS;
        return result;
    }

    /** @brief 返回已启动的会话句柄。 */
    DWORD Handle() const
    {
        return m_handle;
    }

private:
    DWORD m_handle{};
    bool m_started{};
};

/**
 * @brief 使用 Restart Manager 查询占用文件的应用程序名称。
 * @param occupiedPaths 已确认存在共享冲突的路径集合。
 * @param applications 接收去重后的应用程序名称。
 * @return ERROR_SUCCESS 或 Restart Manager 返回的 Win32 错误码。
 */
DWORD QueryOccupyingApplications(const std::vector<OccupiedPath>& occupiedPaths,
    std::vector<std::wstring>& applications)
{
    std::vector<LPCWSTR> resources;
    resources.reserve(occupiedPaths.size());
    for (const OccupiedPath& item : occupiedPaths)
    {
        // Restart Manager 只接受文件资源；目录占用仍会由共享探测直接报告。
        if (!item.isDirectory)
        {
            resources.push_back(item.path.c_str());
        }
    }
    if (resources.empty())
    {
        return ERROR_SUCCESS;
    }
    if (resources.size() > (std::numeric_limits<UINT>::max)())
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    RestartManagerSession session;
    DWORD result = session.Start();
    if (result != ERROR_SUCCESS)
    {
        return result;
    }
    result = RmRegisterResources(session.Handle(), static_cast<UINT>(resources.size()), resources.data(),
        0, nullptr, 0, nullptr);
    if (result != ERROR_SUCCESS)
    {
        return result;
    }

    UINT needed{};
    UINT count{};
    DWORD rebootReasons{};
    result = RmGetList(session.Handle(), &needed, &count, nullptr, &rebootReasons);
    if (result == ERROR_SUCCESS)
    {
        return ERROR_SUCCESS;
    }
    if (result != ERROR_MORE_DATA)
    {
        return result;
    }

    std::vector<RM_PROCESS_INFO> processes(needed);
    // 查询期间进程数量可能变化；按 Restart Manager 返回的新容量有限重试。
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        count = static_cast<UINT>(processes.size());
        result = RmGetList(session.Handle(), &needed, &count, processes.data(), &rebootReasons);
        if (result == ERROR_SUCCESS)
        {
            std::unordered_set<DWORD> processIds;
            for (UINT index = 0; index < count; ++index)
            {
                const RM_PROCESS_INFO& process = processes[index];
                if (!processIds.insert(process.Process.dwProcessId).second)
                {
                    continue;
                }
                if (process.strAppName[0] != L'\0')
                {
                    applications.emplace_back(process.strAppName);
                }
                else
                {
                    applications.push_back(L"进程 PID " + std::to_wstring(process.Process.dwProcessId));
                }
            }
            return ERROR_SUCCESS;
        }
        if (result != ERROR_MORE_DATA)
        {
            return result;
        }
        processes.resize(needed);
    }
    return ERROR_MORE_DATA;
}

/**
 * @brief 生成适合弹窗展示的占用摘要，限制列表长度以免窗口过高。
 * @param occupiedPaths 被占用的路径。
 * @param applications Restart Manager 返回的应用程序名称。
 * @param processQueryError 查询应用程序名称失败时的错误码。
 * @return 完整的中文占用说明。
 */
std::wstring BuildUsageMessage(const std::vector<OccupiedPath>& occupiedPaths,
    const std::vector<std::wstring>& applications, DWORD processQueryError)
{
    std::wstring message = L"检测到 " + std::to_wstring(occupiedPaths.size()) +
        L" 个路径被占用，当前不能移动数据。";
    if (!applications.empty())
    {
        message += L"\r\n\r\n占用程序：";
        for (const std::wstring& application : applications)
        {
            message += L"\r\n  " + application;
        }
    }
    else if (processQueryError != ERROR_SUCCESS)
    {
        message += L"\r\n\r\n无法读取占用进程名称：" + LinkService::FormatWindowsError(processQueryError);
    }

    message += L"\r\n\r\n被占用的路径：";
    constexpr std::size_t maxDisplayedPaths = 6;
    const std::size_t displayCount = (std::min)(occupiedPaths.size(), maxDisplayedPaths);
    for (std::size_t index = 0; index < displayCount; ++index)
    {
        message += L"\r\n  " + occupiedPaths[index].path;
    }
    if (occupiedPaths.size() > displayCount)
    {
        message += L"\r\n  另有 " + std::to_wstring(occupiedPaths.size() - displayCount) + L" 个路径";
    }
    message += L"\r\n\r\n请关闭相关程序后重试。";
    return message;
}

/**
 * @brief 将标准库文件系统错误转换为可展示的宽字符串。
 * @param error 标准库错误码。
 * @return 包含数值错误码和系统说明的文本。
 */
std::wstring FormatFilesystemError(const std::error_code& error)
{
    const std::string detail = error.message();
    return L"错误 " + std::to_wstring(error.value()) + L"（" +
        std::wstring(detail.begin(), detail.end()) + L"）";
}
}

LinkOperationResult LinkService::CreateLink(const std::wstring& linkPath, const std::wstring& targetPath)
{
    if (linkPath.empty() || targetPath.empty())
    {
        return { false, LinkType::Directory, L"请先选择链接路径和实际存储路径。" };
    }
    const std::wstring normalizedLink = NormalizePath(linkPath);
    const std::wstring normalizedTarget = NormalizePath(targetPath);
    LinkOperationResult result;

    if (!ValidateCreateRequest(normalizedLink, normalizedTarget, result.type, result.message))
    {
        return result;
    }

    // Windows 10 开发者模式允许普通用户创建符号链接；旧系统会忽略该位或返回明确错误。
    constexpr DWORD allowUnprivilegedCreate = 0x2;
    DWORD flags = result.type == LinkType::Directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    flags |= allowUnprivilegedCreate;
    if (!CreateSymbolicLinkW(normalizedLink.c_str(), normalizedTarget.c_str(), flags))
    {
        result.message = L"创建链接失败：" + FormatWindowsError(GetLastError());
        return result;
    }

    result.success = true;
    result.message = L"链接已创建。";
    return result;
}

LinkOperationResult LinkService::MoveDataAndCreateLink(const std::wstring& linkPath, const std::wstring& targetPath)
{
    if (linkPath.empty() || targetPath.empty())
    {
        return { false, LinkType::Directory, L"请先选择链接路径和实际存储路径。" };
    }
    const std::wstring normalizedLink = NormalizePath(linkPath);
    const std::wstring normalizedTarget = NormalizePath(targetPath);
    LinkOperationResult result;
    DWORD sourceAttributes{};
    DWORD errorCode{};

    if (!TryGetAttributes(normalizedLink, sourceAttributes, errorCode))
    {
        result.message = L"链接路径中的数据不存在：" + FormatWindowsError(errorCode);
        return result;
    }
    if (IsReparsePoint(sourceAttributes))
    {
        result.message = L"链接路径已经是重解析点。请直接使用“创建链接”，或先手动处理现有链接。";
        return result;
    }
    result.type = (sourceAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? LinkType::Directory : LinkType::File;

    DWORD targetAttributes{};
    if (TryGetAttributes(normalizedTarget, targetAttributes, errorCode))
    {
        result.message = L"实际存储路径已存在。为防止覆盖数据，移动操作要求该路径不存在。";
        return result;
    }
    if (errorCode != ERROR_FILE_NOT_FOUND && errorCode != ERROR_PATH_NOT_FOUND)
    {
        result.message = L"无法检查实际存储路径：" + FormatWindowsError(errorCode);
        return result;
    }
    if (IsSameOrChildPath(normalizedLink, normalizedTarget) || IsSameOrChildPath(normalizedTarget, normalizedLink))
    {
        result.message = L"链接路径和实际存储路径不能互为父子目录。";
        return result;
    }

    const PathUsageCheckResult usage = CheckPathUsage(normalizedLink);
    if (!usage.success || usage.inUse)
    {
        result.message = L"移动已取消。" + usage.message;
        return result;
    }

    std::wstring moveError;
    if (!MoveExistingPath(normalizedLink, normalizedTarget, result.type == LinkType::Directory, moveError))
    {
        result.message = moveError;
        return result;
    }

    LinkOperationResult linkResult = CreateLink(normalizedLink, normalizedTarget);
    if (linkResult.success)
    {
        return linkResult;
    }

    // 只有在链接创建失败后才尝试回滚，避免原路径留空却不提示实际数据位置。
    std::wstring rollbackError;
    if (MoveExistingPath(normalizedTarget, normalizedLink, result.type == LinkType::Directory, rollbackError))
    {
        result.message = L"创建链接失败，数据已回滚到原路径。" + linkResult.message;
    }
    else
    {
        result.message = L"创建链接失败，数据保留在实际存储路径。" + linkResult.message + L" 回滚失败：" + rollbackError;
    }
    return result;
}

PathUsageCheckResult LinkService::CheckPathUsage(const std::wstring& path)
{
    if (path.empty())
    {
        return { false, false, L"请先选择要检查的文件或目录。" };
    }

    const std::wstring normalizedPath = NormalizePath(path);
    DWORD rootAttributes{};
    DWORD error{};
    if (!TryGetAttributes(normalizedPath, rootAttributes, error))
    {
        return { false, false, L"要检查的路径不存在：" + FormatWindowsError(error) };
    }

    std::vector<OccupiedPath> occupiedPaths;
    if (!InspectPathUsage(normalizedPath, occupiedPaths, error))
    {
        return { false, false, L"无法检查路径占用：" + normalizedPath + L"。" + FormatWindowsError(error) };
    }

    std::uint64_t checkedCount = 1;
    if ((rootAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && !IsReparsePoint(rootAttributes))
    {
        std::error_code iteratorError;
        std::filesystem::recursive_directory_iterator iterator(normalizedPath,
            std::filesystem::directory_options::none, iteratorError);
        const std::filesystem::recursive_directory_iterator end;
        if (iteratorError)
        {
            return { false, false, L"无法扫描目录内容：" + normalizedPath + L"。" +
                FormatFilesystemError(iteratorError) };
        }

        while (iterator != end)
        {
            const std::wstring currentPath = iterator->path().wstring();
            if (!InspectPathUsage(currentPath, occupiedPaths, error))
            {
                return { false, false, L"无法检查路径占用：" + currentPath + L"。" + FormatWindowsError(error) };
            }
            ++checkedCount;
            iterator.increment(iteratorError);
            if (iteratorError)
            {
                return { false, false, L"扫描目录时发生错误：" + normalizedPath + L"。" +
                    FormatFilesystemError(iteratorError) };
            }
        }
    }

    if (occupiedPaths.empty())
    {
        return { true, false, L"当前未发现会阻止移动的文件占用，已检查 " +
            std::to_wstring(checkedCount) + L" 个路径。" };
    }

    std::vector<std::wstring> applications;
    const DWORD processQueryError = QueryOccupyingApplications(occupiedPaths, applications);
    return { true, true, BuildUsageMessage(occupiedPaths, applications, processQueryError) };
}

bool LinkService::IsDirectory(const std::wstring& path)
{
    DWORD attributes{};
    DWORD error{};
    return TryGetAttributes(path, attributes, error) && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring LinkService::NormalizePath(const std::wstring& path)
{
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(std::filesystem::path(path), ec);
    return ec ? path : absolute.lexically_normal().wstring();
}

std::wstring LinkService::FormatWindowsError(unsigned long error)
{
    LPWSTR message{};
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(flags, nullptr, error, 0, reinterpret_cast<LPWSTR>(&message), 0, nullptr);
    std::wstring text = length != 0 && message != nullptr ? message : L"未知系统错误";
    if (message)
    {
        LocalFree(message);
    }
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n'))
    {
        text.pop_back();
    }
    return L"错误 " + std::to_wstring(error) + L"（" + text + L"）";
}

bool LinkService::ValidateCreateRequest(const std::wstring& linkPath, const std::wstring& targetPath,
    LinkType& type, std::wstring& error)
{
    if (linkPath.empty() || targetPath.empty())
    {
        error = L"请先选择链接路径和实际存储路径。";
        return false;
    }
    if (CompareStringOrdinal(linkPath.c_str(), -1, targetPath.c_str(), -1, TRUE) == CSTR_EQUAL)
    {
        error = L"链接路径不能与实际存储路径相同。";
        return false;
    }

    DWORD linkAttributes{};
    DWORD errorCode{};
    if (TryGetAttributes(linkPath, linkAttributes, errorCode))
    {
        error = L"链接路径已存在。为防止覆盖现有数据，创建链接要求该路径不存在。";
        return false;
    }
    if (errorCode != ERROR_FILE_NOT_FOUND && errorCode != ERROR_PATH_NOT_FOUND)
    {
        error = L"无法检查链接路径：" + FormatWindowsError(errorCode);
        return false;
    }

    DWORD targetAttributes{};
    if (!TryGetAttributes(targetPath, targetAttributes, errorCode))
    {
        error = L"实际存储路径不存在：" + FormatWindowsError(errorCode);
        return false;
    }
    type = (targetAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? LinkType::Directory : LinkType::File;
    return true;
}

bool LinkService::MoveExistingPath(const std::wstring& source, const std::wstring& target,
    bool isDirectory, std::wstring& error)
{
    if (!EnsureParentDirectory(target, error))
    {
        return false;
    }

    DWORD moveFlags = MOVEFILE_WRITE_THROUGH;
    if (!isDirectory)
    {
        moveFlags |= MOVEFILE_COPY_ALLOWED;
    }
    if (MoveFileExW(source.c_str(), target.c_str(), moveFlags))
    {
        return true;
    }

    // 目录跨卷不能由 MoveFileEx 直接完成。先完整复制，确认目标存在后才删除原数据。
    if (isDirectory)
    {
        std::error_code copyError;
        std::filesystem::copy(source, target,
            std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks,
            copyError);
        if (copyError)
        {
            const std::string detail = copyError.message();
            error = L"移动目录失败，且跨卷复制也失败：" + std::wstring(detail.begin(), detail.end());
            return false;
        }

        std::error_code removeError;
        std::filesystem::remove_all(source, removeError);
        if (removeError)
        {
            const std::string detail = removeError.message();
            error = L"目录已复制到实际存储路径，但无法删除原目录，因此没有创建链接：" +
                std::wstring(detail.begin(), detail.end());
            return false;
        }
        return true;
    }

    error = L"移动文件失败：" + FormatWindowsError(GetLastError());
    return false;
}
}

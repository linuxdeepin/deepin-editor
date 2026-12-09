// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

// handleImageRequest / handlePageRequest 定义于 markdownview.cpp 匿名命名空间，
// 测试 TU 直接包含实现文件即可无侵入访问。
#include "markdownview.cpp"

#include <QFile>
#include <QTemporaryDir>
#include <QUrl>

// 分支清单（handleImageRequest）：
// B1: url.host() 非空 → path = '/' + host + path（URL 规范化还原）
// B2: !fi.exists() || !fi.isFile() → false（缺失/目录）
// B3: canonical.isEmpty() || !mime.startsWith("image/") → false（遍历/非图片）
// B4: QFile::open 失败 → false（防御分支）
// B5: 通过校验 → true + mime + data
// handlePageRequest：
// P1: 路径不在 /editor/markdown/web 下 → false
// P2: qrc 资源存在 → true + mime + data
// P3: 资源缺失 → false

namespace {

QString makeFile(const QString &path, const QByteArray &content)
{
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(content);
    f.close();
    return path;
}

QString mdimgUrlFor(const QString &absPath)
{
    QUrl u;
    u.setScheme(QStringLiteral("mdimg"));
    u.setPath(absPath);
    return u.toString();
}

}  // namespace

class MarkdownSchemeHandlerTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_TRUE(tmpDir.isValid());
        mimeType.clear();
        data.clear();
        error.clear();
    }

    bool requestImage(const QString &url)
    {
        return handleImageRequest(QUrl(url), &mimeType, &data, &error);
    }

    bool requestPage(const QString &url)
    {
        return handlePageRequest(QUrl(url), &mimeType, &data, &error);
    }

    QString makeImageFile(const QString &name)
    {
        return makeFile(tmpDir.filePath(name),
                        QByteArray("\x89PNG\r\n\x1a\nIHDR", 12));   // PNG 魔数 + 载荷
    }

    QTemporaryDir tmpDir;
    QByteArray mimeType;
    QByteArray data;
    QString error;
};

TEST_F(MarkdownSchemeHandlerTest, Image_LocalImageFile_RepliesWithImageMimeAndContent)
{
    const QString img = makeImageFile("ok.png");

    EXPECT_TRUE(requestImage(mdimgUrlFor(img)));
    EXPECT_EQ(mimeType, QByteArray("image/png"));
    EXPECT_EQ(data, QByteArray("\x89PNG\r\n\x1a\nIHDR", 12));
    EXPECT_TRUE(error.isEmpty());
}

TEST_F(MarkdownSchemeHandlerTest, Image_MissingResource_Fails)
{
    EXPECT_FALSE(requestImage(mdimgUrlFor(tmpDir.filePath("absent.png"))));
    EXPECT_FALSE(error.isEmpty());
    EXPECT_TRUE(data.isEmpty());
}

TEST_F(MarkdownSchemeHandlerTest, Image_DirectoryTarget_Fails)
{
    EXPECT_FALSE(requestImage(mdimgUrlFor(tmpDir.path())));
    EXPECT_FALSE(error.isEmpty());
}

TEST_F(MarkdownSchemeHandlerTest, Image_NonImageFile_Fails)
{
    const QString txt = makeFile(tmpDir.filePath("notes.txt"), "plain text");
    EXPECT_FALSE(requestImage(mdimgUrlFor(txt)));
    EXPECT_FALSE(error.isEmpty());
    EXPECT_TRUE(data.isEmpty());
}

TEST_F(MarkdownSchemeHandlerTest, Image_EmptyFile_Fails)
{
    const QString empty = makeFile(tmpDir.filePath("empty.bin"), QByteArray());
    EXPECT_FALSE(requestImage(mdimgUrlFor(empty)));
    EXPECT_FALSE(error.isEmpty());
}

TEST_F(MarkdownSchemeHandlerTest, Image_SymlinkToTextFile_CanonicalResolvedAndReplies)
{
    QTemporaryDir otherDir;
    ASSERT_TRUE(otherDir.isValid());
    const QString realTxt = makeFile(otherDir.filePath("data.txt"), "plain payload\n");
    const QString link = tmpDir.filePath("alias.png");
    ASSERT_TRUE(QFile::link(realTxt, link));

    // MIME 按链接名 .png 判定，canonical 解析到真实文本文件 → 供给成功
    EXPECT_TRUE(requestImage(mdimgUrlFor(link)));
    EXPECT_EQ(mimeType, QByteArray("image/png"));
    EXPECT_EQ(data, QByteArray("plain payload\n"));
}

TEST_F(MarkdownSchemeHandlerTest, Image_RelativeTraversalResolvedToImage_Replies)
{
    const QString img = makeImageFile("real.png");
    QDir(tmpDir.path()).mkpath(QStringLiteral("sub"));
    const QString withDotDot = tmpDir.path() + QStringLiteral("/sub/../real.png");

    EXPECT_TRUE(requestImage(mdimgUrlFor(withDotDot)));
    EXPECT_EQ(mimeType, QByteArray("image/png"));
}

TEST_F(MarkdownSchemeHandlerTest, Image_UrlWithHost_PathReconstructedPrefixed)
{
    const QString img = makeImageFile("h.png");
    QUrl u;
    u.setScheme(QStringLiteral("mdimg"));
    u.setHost(QStringLiteral("missingseg"));
    u.setPath(img);

    // 重建路径 /missingseg/<abs> 不存在 → 失败（若未还原 host 会误命中真实文件）
    EXPECT_FALSE(requestImage(u.toString()));
}

TEST_F(MarkdownSchemeHandlerTest, Page_KnownResource_ServesFromQrc)
{
    EXPECT_TRUE(requestPage(QStringLiteral("mdpage:///editor/markdown/web/milkdown.html")));
    EXPECT_EQ(mimeType, QByteArray("text/html"));
    EXPECT_TRUE(data.contains("Markdown Preview"));
}

TEST_F(MarkdownSchemeHandlerTest, Page_OutsideWebRoot_Fails)
{
    EXPECT_FALSE(requestPage(QStringLiteral("mdpage:///etc/passwd")));
    EXPECT_FALSE(error.isEmpty());
}

TEST_F(MarkdownSchemeHandlerTest, Page_MissingResource_Fails)
{
    EXPECT_FALSE(requestPage(QStringLiteral("mdpage:///editor/markdown/web/nope.js")));
    EXPECT_FALSE(error.isEmpty());
}

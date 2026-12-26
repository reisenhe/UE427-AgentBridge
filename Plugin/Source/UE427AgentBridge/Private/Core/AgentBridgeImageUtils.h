// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "IImageWrapper.h"

class FViewport;

struct FAgentBridgeImageTile
{
	TArray<FColor> Pixels;
	int32 Width = 0;
	int32 Height = 0;
	FString Label;
};

/**
 * 零外部依赖的图像处理、像素字水印绘制、Contact Sheet 拼图与目录滚动清理工具集。
 */
namespace AgentBridgeImageUtils
{
	/** 从指定 FViewport 同步刷新并读取 BGRA FColor 像素（强制 Alpha=255）。 */
	bool CaptureViewportPixels(FViewport* Viewport, TArray<FColor>& OutPixels, int32& OutWidth, int32& OutHeight, FString& OutError, bool bForceRedraw = true);

	/** 将像素缓冲缩放至目标尺寸。 */
	void ResizePixels(const TArray<FColor>& Src, int32 SrcW, int32 SrcH, int32 DstW, int32 DstH, TArray<FColor>& OutDst);

	/** 在图像指定位置绘制带深色半透明底条的清晰 5x7 像素字标签（支持数字、字母与常用符号）。 */
	void DrawHudLabel(TArray<FColor>& Pixels, int32 Width, int32 Height, int32 X, int32 Y, const FString& Text, int32 Scale = 2);

	/** 将多张等尺寸小图按网格拼接为单张 Contact Sheet（带 2px 深灰分隔线）。 */
	bool ComposeContactSheet(
		const TArray<FAgentBridgeImageTile>& Tiles,
		int32 Columns,
		TArray<FColor>& OutPixels,
		int32& OutWidth,
		int32& OutHeight);

	/** 编码为 JPEG 或 PNG 并写入磁盘。 */
	bool SavePixelsToImage(
		const TArray<FColor>& Pixels,
		int32 Width,
		int32 Height,
		const FString& OutputPath,
		EImageFormat ImageFormat,
		int32 Quality,
		FString& OutError);

	/** 自动按修改时间淘汰 Captures 目录下超出数量或容量配额的旧文件。 */
	void PruneCaptureDirectory(const FString& CaptureDir, int32 MaxFiles = 50, int64 MaxTotalBytes = 100LL * 1024LL * 1024LL);
}

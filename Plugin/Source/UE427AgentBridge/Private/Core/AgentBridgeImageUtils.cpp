// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Core/AgentBridgeImageUtils.h"

#include "HAL/FileManager.h"
#include "IImageWrapperModule.h"
#include "ImageUtils.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "RenderingThread.h"
#include "UnrealClient.h"

namespace AgentBridgeImageUtils
{
	namespace Font5x7
	{
		struct FGlyph
		{
			TCHAR Ch;
			uint8 Rows[7];
		};

		// 极简 5x7 位图点阵（每行低 5 位有效，高位在左），覆盖 HUD 数值与时间戳全部常用字符
		static const FGlyph Glyphs[] = {
			{TEXT(' '), {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
			{TEXT('0'), {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
			{TEXT('1'), {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
			{TEXT('2'), {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
			{TEXT('3'), {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
			{TEXT('4'), {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
			{TEXT('5'), {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
			{TEXT('6'), {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
			{TEXT('7'), {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
			{TEXT('8'), {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
			{TEXT('9'), {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
			{TEXT('A'), {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
			{TEXT('B'), {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
			{TEXT('C'), {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
			{TEXT('D'), {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
			{TEXT('E'), {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
			{TEXT('F'), {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
			{TEXT('G'), {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
			{TEXT('H'), {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
			{TEXT('I'), {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
			{TEXT('J'), {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
			{TEXT('K'), {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
			{TEXT('L'), {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
			{TEXT('M'), {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
			{TEXT('N'), {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
			{TEXT('O'), {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
			{TEXT('P'), {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
			{TEXT('Q'), {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
			{TEXT('R'), {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
			{TEXT('S'), {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
			{TEXT('T'), {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
			{TEXT('U'), {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
			{TEXT('V'), {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
			{TEXT('W'), {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
			{TEXT('X'), {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
			{TEXT('Y'), {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
			{TEXT('Z'), {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
			{TEXT('+'), {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
			{TEXT('-'), {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
			{TEXT('.'), {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
			{TEXT(':'), {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
			{TEXT('='), {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
			{TEXT('|'), {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
			{TEXT('/'), {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
			{TEXT('_'), {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
			{TEXT('#'), {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}},
			{TEXT('%'), {0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13}},
			{TEXT('('), {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
			{TEXT(')'), {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}}
		};

		static const uint8* FindGlyph(TCHAR Ch)
		{
			const TCHAR Upper = FChar::ToUpper(Ch);
			for (const FGlyph& G : Glyphs)
			{
				if (G.Ch == Upper)
				{
					return G.Rows;
				}
			}
			return Glyphs[0].Rows;
		}
	} // namespace Font5x7

	bool CaptureViewportPixels(FViewport* Viewport, TArray<FColor>& OutPixels, int32& OutWidth, int32& OutHeight, FString& OutError, bool bForceRedraw)
	{
		if (Viewport == nullptr)
		{
			OutError = TEXT("Target FViewport is null.");
			return false;
		}

		const FIntPoint Size = Viewport->GetSizeXY();
		if (Size.X <= 0 || Size.Y <= 0)
		{
			OutError = TEXT("Target viewport has zero dimensions.");
			return false;
		}

		if (bForceRedraw)
		{
			Viewport->Draw(true);
			FlushRenderingCommands();
		}

		OutPixels.Reset();
		FReadSurfaceDataFlags ReadFlags(RCM_UNorm, CubeFace_MAX);
		ReadFlags.SetLinearToGamma(false);
		if (!Viewport->ReadPixels(OutPixels, ReadFlags) || OutPixels.Num() != Size.X * Size.Y)
		{
			OutError = TEXT("FViewport::ReadPixels failed or returned unexpected pixel count.");
			return false;
		}

		for (FColor& Pixel : OutPixels)
		{
			Pixel.A = 255;
		}

		OutWidth = Size.X;
		OutHeight = Size.Y;
		return true;
	}

	void ResizePixels(const TArray<FColor>& Src, int32 SrcW, int32 SrcH, int32 DstW, int32 DstH, TArray<FColor>& OutDst)
	{
		if (SrcW == DstW && SrcH == DstH)
		{
			OutDst = Src;
			return;
		}
		OutDst.SetNumUninitialized(DstW * DstH);
		FImageUtils::ImageResize(SrcW, SrcH, Src, DstW, DstH, OutDst, false, true);
	}

	void DrawHudLabel(TArray<FColor>& Pixels, int32 Width, int32 Height, int32 X, int32 Y, const FString& Text, int32 Scale)
	{
		if (Text.IsEmpty() || Width <= 0 || Height <= 0 || Pixels.Num() != Width * Height)
		{
			return;
		}

		const int32 S = FMath::Clamp(Scale, 1, 4);
		const int32 PadX = 4 * S;
		const int32 PadY = 3 * S;
		const int32 CharAdvance = 6 * S;
		const int32 BoxW = Text.Len() * CharAdvance - S + PadX * 2;
		const int32 BoxH = 7 * S + PadY * 2;

		const int32 X0 = FMath::Clamp(X, 0, Width - 1);
		const int32 Y0 = FMath::Clamp(Y, 0, Height - 1);
		const int32 X1 = FMath::Clamp(X + BoxW, 0, Width);
		const int32 Y1 = FMath::Clamp(Y + BoxH, 0, Height);

		// 半透明深色背景条，保证在亮/暗场景下文字都极度清晰
		for (int32 Py = Y0; Py < Y1; ++Py)
		{
			for (int32 Px = X0; Px < X1; ++Px)
			{
				FColor& Dst = Pixels[Py * Width + Px];
				Dst.R = static_cast<uint8>(Dst.R * 0.25f);
				Dst.G = static_cast<uint8>(Dst.G * 0.25f);
				Dst.B = static_cast<uint8>(Dst.B * 0.25f);
				Dst.A = 255;
			}
		}

		const FColor TextColor(250, 250, 240, 255);
		int32 CursorX = X + PadX;
		const int32 CursorY = Y + PadY;

		for (int32 Idx = 0; Idx < Text.Len(); ++Idx)
		{
			const uint8* Rows = Font5x7::FindGlyph(Text[Idx]);
			for (int32 Row = 0; Row < 7; ++Row)
			{
				const uint8 Bits = Rows[Row];
				for (int32 Col = 0; Col < 5; ++Col)
				{
					if ((Bits & (1 << (4 - Col))) == 0)
					{
						continue;
					}
					for (int32 Sy = 0; Sy < S; ++Sy)
					{
						const int32 Py = CursorY + Row * S + Sy;
						if (Py < 0 || Py >= Height)
						{
							continue;
						}
						for (int32 Sx = 0; Sx < S; ++Sx)
						{
							const int32 Px = CursorX + Col * S + Sx;
							if (Px >= 0 && Px < Width)
							{
								Pixels[Py * Width + Px] = TextColor;
							}
						}
					}
				}
			}
			CursorX += CharAdvance;
		}
	}

	bool ComposeContactSheet(
		const TArray<FAgentBridgeImageTile>& Tiles,
		int32 Columns,
		TArray<FColor>& OutPixels,
		int32& OutWidth,
		int32& OutHeight)
	{
		if (Tiles.Num() == 0)
		{
			return false;
		}

		const int32 TileW = Tiles[0].Width;
		const int32 TileH = Tiles[0].Height;
		if (TileW <= 0 || TileH <= 0)
		{
			return false;
		}

		const int32 Cols = FMath::Clamp(Columns, 1, Tiles.Num());
		const int32 Rows = FMath::DivideAndRoundUp(Tiles.Num(), Cols);
		const int32 Gap = 2;

		OutWidth = Cols * TileW + (Cols - 1) * Gap;
		OutHeight = Rows * TileH + (Rows - 1) * Gap;
		OutPixels.Init(FColor(24, 24, 28, 255), OutWidth * OutHeight);

		for (int32 i = 0; i < Tiles.Num(); ++i)
		{
			const FAgentBridgeImageTile& Tile = Tiles[i];
			if (Tile.Pixels.Num() != TileW * TileH)
			{
				continue;
			}

			TArray<FColor> TileCopy = Tile.Pixels;
			if (!Tile.Label.IsEmpty())
			{
				DrawHudLabel(TileCopy, TileW, TileH, 6, 6, Tile.Label, TileW >= 420 ? 2 : 1);
			}

			const int32 Col = i % Cols;
			const int32 Row = i / Cols;
			const int32 BaseX = Col * (TileW + Gap);
			const int32 BaseY = Row * (TileH + Gap);

			for (int32 y = 0; y < TileH; ++y)
			{
				FMemory::Memcpy(
					&OutPixels[(BaseY + y) * OutWidth + BaseX],
					&TileCopy[y * TileW],
					TileW * sizeof(FColor));
			}
		}

		return true;
	}

	bool SavePixelsToImage(
		const TArray<FColor>& Pixels,
		int32 Width,
		int32 Height,
		const FString& OutputPath,
		EImageFormat ImageFormat,
		int32 Quality,
		FString& OutError)
	{
		if (Width <= 0 || Height <= 0 || Pixels.Num() != Width * Height)
		{
			OutError = TEXT("Invalid pixel buffer dimensions.");
			return false;
		}

		IImageWrapperModule& ImageWrapperModule = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule.CreateImageWrapper(ImageFormat);
		if (!ImageWrapper.IsValid() || !ImageWrapper->SetRaw(Pixels.GetData(), Pixels.Num() * sizeof(FColor), Width, Height, ERGBFormat::BGRA, 8))
		{
			OutError = TEXT("IImageWrapper::SetRaw failed.");
			return false;
		}

		const int32 CompressionArg = (ImageFormat == EImageFormat::JPEG) ? FMath::Clamp(Quality, 1, 100) : 0;
		const TArray64<uint8>& Compressed = ImageWrapper->GetCompressed(CompressionArg);
		if (Compressed.Num() == 0)
		{
			OutError = TEXT("IImageWrapper::GetCompressed returned empty buffer.");
			return false;
		}

		IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutputPath), true);
		if (!FFileHelper::SaveArrayToFile(Compressed, *OutputPath))
		{
			OutError = FString::Printf(TEXT("Failed to save image file: %s"), *OutputPath);
			return false;
		}

		return true;
	}

	void PruneCaptureDirectory(const FString& CaptureDir, int32 MaxFiles, int64 MaxTotalBytes)
	{
		struct FCaptureFileInfo
		{
			FString FullPath;
			FDateTime ModTime;
			int64 SizeBytes = 0;
		};

		TArray<FCaptureFileInfo> Files;
		IFileManager& FileManager = IFileManager::Get();
		FileManager.IterateDirectory(*CaptureDir, [&Files, &FileManager](const TCHAR* FilenameOrDir, bool bIsDirectory) -> bool
		{
			if (!bIsDirectory)
			{
				FCaptureFileInfo Info;
				Info.FullPath = FilenameOrDir;
				Info.ModTime = FileManager.GetTimeStamp(FilenameOrDir);
				Info.SizeBytes = FileManager.FileSize(FilenameOrDir);
				Files.Add(MoveTemp(Info));
			}
			return true;
		});

		Files.Sort([](const FCaptureFileInfo& A, const FCaptureFileInfo& B)
		{
			return A.ModTime > B.ModTime;
		});

		int32 KeptCount = 0;
		int64 KeptBytes = 0;
		for (int32 i = 0; i < Files.Num(); ++i)
		{
			const bool bMustKeepNewest = (i == 0 && MaxFiles > 0);
			const bool bWithinLimits = (KeptCount + 1 <= MaxFiles) && (KeptBytes + Files[i].SizeBytes <= MaxTotalBytes);
			if (bMustKeepNewest || bWithinLimits)
			{
				++KeptCount;
				KeptBytes += FMath::Max<int64>(0, Files[i].SizeBytes);
			}
			else
			{
				FileManager.Delete(*Files[i].FullPath, false, true, true);
			}
		}
	}
}

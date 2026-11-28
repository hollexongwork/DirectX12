#pragma once

#define WIN32_LEAN_AND_MEAN 
#define _CRT_SECURE_NO_WARNINGS

#include <fstream>
#include <memory>

#include <vector>
#include <list>
#include <unordered_map>
#include <algorithm>

#include <string>
#include <cassert>

#include <typeinfo>

#include <Windows.h>
#include <mmsystem.h>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
using namespace Microsoft::WRL;


#include <DirectXMath.h>
using namespace DirectX;


#pragma comment( lib, "winmm.lib" )
#pragma comment( lib, "d3d12.lib" )
#pragma comment( lib, "dxgi.lib" )

// コンパイル済みシェーダ (.cso) の出力ディレクトリ (DirectX12.vcxproj の FxCompile 既定と一致させる)。
// Debug は /Od /Zi のバイトコードを Shader/cso/Debug/ に書き、Release の最適化済み .cso を上書きしない。
#if defined(_DEBUG)
#define SHADER_CSO_DIR "Shader/cso/Debug/"
#else
#define SHADER_CSO_DIR "Shader/cso/"
#endif




HWND GetWindow();

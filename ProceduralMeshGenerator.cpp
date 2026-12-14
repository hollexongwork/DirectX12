#include "Main.h"
#include "ProceduralMeshGenerator.h"

#include <random>
#include <unordered_map>
#include <cmath>
#include <algorithm>

namespace
{
	constexpr float PM_PI = 3.14159265358979323846f;
	constexpr float PM_TWO_PI = 6.28318530717958647692f;

	inline XMVECTOR Load(const XMFLOAT3& V) { return XMLoadFloat3(&V); }

	inline XMFLOAT3 Store(FXMVECTOR V)
	{
		XMFLOAT3 out;
		XMStoreFloat3(&out, V);
		return out;
	}

	inline XMFLOAT3 Normalize(const XMFLOAT3& V, const XMFLOAT3& Fallback = { 0.0f, 1.0f, 0.0f })
	{
		XMVECTOR v = Load(V);
		if (XMVectorGetX(XMVector3LengthSq(v)) < 1.0e-20f)
		{
			return Fallback;
		}
		return Store(XMVector3Normalize(v));
	}

	// 巻き順 (v0, v1, v2) の幾何法線 (正規化なし、面積の 2 倍の長さ)
	inline XMVECTOR GeometricNormal(const XMFLOAT3& P0, const XMFLOAT3& P1, const XMFLOAT3& P2)
	{
		return XMVector3Cross(XMVectorSubtract(Load(P1), Load(P0)),
			XMVectorSubtract(Load(P2), Load(P0)));
	}

	inline VERTEX_3D MakeVertex(const XMFLOAT3& Position, const XMFLOAT3& Normal, const XMFLOAT2& UV)
	{
		VERTEX_3D v;
		v.Position = Position;
		v.Normal = Normal;
		v.Tangent = { 1.0f, 0.0f, 0.0f };
		v.TexCoord = UV;
		v.Color = { 1.0f, 1.0f, 1.0f, 1.0f };
		return v;
	}

	// 法線と直交する任意の接線 (BuildTBN のフォールバックと同じ規則)
	inline XMFLOAT3 FallbackTangent(const XMFLOAT3& N)
	{
		const XMFLOAT3 up = (fabsf(N.y) < 0.999f) ? XMFLOAT3{ 0.0f, 1.0f, 0.0f } : XMFLOAT3{ 1.0f, 0.0f, 0.0f };
		return Normalize(Store(XMVector3Cross(Load(up), Load(N))), { 1.0f, 0.0f, 0.0f });
	}
}


// ============================================================
//  FProceduralMeshData
// ============================================================

bool FProceduralMeshData::IsEmpty() const
{
	for (const FProceduralMeshSection& section : Sections)
	{
		if (!section.IsEmpty()) return false;
	}
	return true;
}

unsigned int FProceduralMeshData::GetNumVertices() const
{
	unsigned int count = 0;
	for (const FProceduralMeshSection& section : Sections)
	{
		count += static_cast<unsigned int>(section.Vertices.size());
	}
	return count;
}

unsigned int FProceduralMeshData::GetNumTriangles() const
{
	unsigned int count = 0;
	for (const FProceduralMeshSection& section : Sections)
	{
		count += section.GetNumTriangles();
	}
	return count;
}

FProceduralMeshData FProceduralMeshData::FromSection(FProceduralMeshSection Section)
{
	FProceduralMeshData data;
	data.Sections.emplace_back(std::move(Section));
	return data;
}

unsigned long long FProceduralMeshData::ComputeGeometryHash() const
{
	// FNV-1a 64bit
	unsigned long long hash = 14695981039346656037ULL;
	auto Mix = [&hash](const void* Data, size_t Size)
		{
			const unsigned char* bytes = static_cast<const unsigned char*>(Data);
			for (size_t i = 0; i < Size; ++i)
			{
				hash ^= bytes[i];
				hash *= 1099511628211ULL;
			}
		};

	const unsigned int sectionCount = static_cast<unsigned int>(Sections.size());
	Mix(&sectionCount, sizeof(sectionCount));

	for (const FProceduralMeshSection& section : Sections)
	{
		for (const VERTEX_3D& v : section.Vertices)
		{
			Mix(&v.Position, sizeof(v.Position));
		}
		if (!section.Indices.empty())
		{
			Mix(section.Indices.data(), section.Indices.size() * sizeof(unsigned int));
		}
	}
	return hash;
}


// ============================================================
//  FProceduralNoise (改良版 Perlin ノイズ)
// ============================================================

FProceduralNoise::FProceduralNoise(unsigned int Seed)
{
	unsigned char perm[256];
	for (int i = 0; i < 256; ++i)
	{
		perm[i] = static_cast<unsigned char>(i);
	}

	std::mt19937 rng(Seed);
	for (int i = 255; i > 0; --i)
	{
		std::uniform_int_distribution<int> dist(0, i);
		const int j = dist(rng);
		std::swap(perm[i], perm[j]);
	}

	for (int i = 0; i < 512; ++i)
	{
		m_Perm[i] = perm[i & 255];
	}
}

float FProceduralNoise::Grad(int hash, float x, float y, float z)
{
	// 12 本の勾配ベクトル (立方体の辺の中点方向) から選ぶ
	const int h = hash & 15;
	const float u = (h < 8) ? x : y;
	const float v = (h < 4) ? y : ((h == 12 || h == 14) ? x : z);
	return (((h & 1) == 0) ? u : -u) + (((h & 2) == 0) ? v : -v);
}

float FProceduralNoise::Noise3D(float x, float y, float z) const
{
	const float fx = floorf(x);
	const float fy = floorf(y);
	const float fz = floorf(z);

	const int X = static_cast<int>(fx) & 255;
	const int Y = static_cast<int>(fy) & 255;
	const int Z = static_cast<int>(fz) & 255;

	x -= fx;
	y -= fy;
	z -= fz;

	const float u = Fade(x);
	const float v = Fade(y);
	const float w = Fade(z);

	const int A = m_Perm[X] + Y;
	const int AA = m_Perm[A] + Z;
	const int AB = m_Perm[A + 1] + Z;
	const int B = m_Perm[X + 1] + Y;
	const int BA = m_Perm[B] + Z;
	const int BB = m_Perm[B + 1] + Z;

	return Lerp(
		Lerp(
			Lerp(Grad(m_Perm[AA], x, y, z), Grad(m_Perm[BA], x - 1.0f, y, z), u),
			Lerp(Grad(m_Perm[AB], x, y - 1.0f, z), Grad(m_Perm[BB], x - 1.0f, y - 1.0f, z), u),
			v),
		Lerp(
			Lerp(Grad(m_Perm[AA + 1], x, y, z - 1.0f), Grad(m_Perm[BA + 1], x - 1.0f, y, z - 1.0f), u),
			Lerp(Grad(m_Perm[AB + 1], x, y - 1.0f, z - 1.0f), Grad(m_Perm[BB + 1], x - 1.0f, y - 1.0f, z - 1.0f), u),
			v),
		w);
}

float FProceduralNoise::Noise2D(float x, float y) const
{
	// 3D ノイズの z = 定数スライス (格子点を避けるため半端な値)
	return Noise3D(x, y, 0.37f);
}

float FProceduralNoise::FBM2D(float x, float y, unsigned int Octaves, float Lacunarity, float Persistence) const
{
	float sum = 0.0f;
	float amplitude = 1.0f;
	float frequency = 1.0f;
	float norm = 0.0f;

	for (unsigned int i = 0; i < Octaves; ++i)
	{
		sum += Noise2D(x * frequency, y * frequency) * amplitude;
		norm += amplitude;
		amplitude *= Persistence;
		frequency *= Lacunarity;
	}
	return (norm > 0.0f) ? sum / norm : 0.0f;
}

float FProceduralNoise::Ridged2D(float x, float y, unsigned int Octaves, float Lacunarity, float Persistence, float Gain) const
{
	float sum = 0.0f;
	float amplitude = 1.0f;
	float frequency = 1.0f;
	float norm = 0.0f;
	float weight = 1.0f;

	for (unsigned int i = 0; i < Octaves; ++i)
	{
		float n = 1.0f - fabsf(Noise2D(x * frequency, y * frequency));	// 尾根 (noise = 0) で 1
		n = n * n * weight;
		weight = n * Gain;
		weight = (weight < 0.0f) ? 0.0f : (weight > 1.0f) ? 1.0f : weight;
		sum += n * amplitude;
		norm += amplitude;
		amplitude *= Persistence;
		frequency *= Lacunarity;
	}
	return (norm > 0.0f) ? sum / norm : 0.0f;
}

float FProceduralNoise::FBM3D(float x, float y, float z, unsigned int Octaves, float Lacunarity, float Persistence) const
{
	float sum = 0.0f;
	float amplitude = 1.0f;
	float frequency = 1.0f;
	float norm = 0.0f;

	for (unsigned int i = 0; i < Octaves; ++i)
	{
		sum += Noise3D(x * frequency, y * frequency, z * frequency) * amplitude;
		norm += amplitude;
		amplitude *= Persistence;
		frequency *= Lacunarity;
	}
	return (norm > 0.0f) ? sum / norm : 0.0f;
}


// ============================================================
//  FProceduralMeshBuilder : 内部ヘルパ
// ============================================================

void FProceduralMeshBuilder::AddTriangleOriented(FProceduralMeshSection& Section,
	unsigned int I0, unsigned int I1, unsigned int I2)
{
	const VERTEX_3D& v0 = Section.Vertices[I0];
	const VERTEX_3D& v1 = Section.Vertices[I1];
	const VERTEX_3D& v2 = Section.Vertices[I2];

	const XMVECTOR geometric = GeometricNormal(v0.Position, v1.Position, v2.Position);

	// 縮退三角形 (極など) は追加しない
	if (XMVectorGetX(XMVector3LengthSq(geometric)) < 1.0e-16f)
	{
		return;
	}

	const XMVECTOR reference = XMVectorAdd(XMVectorAdd(Load(v0.Normal), Load(v1.Normal)), Load(v2.Normal));
	const bool bFlip = XMVectorGetX(XMVector3Dot(geometric, reference)) < 0.0f;

	Section.Indices.push_back(I0);
	Section.Indices.push_back(bFlip ? I2 : I1);
	Section.Indices.push_back(bFlip ? I1 : I2);
}


// ============================================================
//  パラメトリック曲面
// ============================================================

FProceduralMeshSection FProceduralMeshBuilder::CreateParametricSurface(
	const FSurfaceFunc& Surface, unsigned int ColumnsU, unsigned int RowsV, const XMFLOAT2& UVScale)
{
	FProceduralMeshSection section;

	const unsigned int cols = (ColumnsU < 1) ? 1 : ColumnsU;
	const unsigned int rows = (RowsV < 1) ? 1 : RowsV;

	section.Vertices.reserve((cols + 1) * (rows + 1));
	section.Indices.reserve(cols * rows * 6);

	for (unsigned int r = 0; r <= rows; ++r)
	{
		const float v = static_cast<float>(r) / static_cast<float>(rows);
		for (unsigned int c = 0; c <= cols; ++c)
		{
			const float u = static_cast<float>(c) / static_cast<float>(cols);

			XMFLOAT3 position{};
			XMFLOAT3 normal{ 0.0f, 1.0f, 0.0f };
			Surface(u, v, position, normal);

			section.Vertices.push_back(MakeVertex(position, Normalize(normal),
				{ u * UVScale.x, v * UVScale.y }));
		}
	}

	// 巻き順は頂点法線を基準に AddTriangleOriented が決める
	const unsigned int stride = cols + 1;
	for (unsigned int r = 0; r < rows; ++r)
	{
		for (unsigned int c = 0; c < cols; ++c)
		{
			const unsigned int i0 = r * stride + c;
			const unsigned int i1 = i0 + 1;
			const unsigned int i2 = i0 + stride;
			const unsigned int i3 = i2 + 1;

			AddTriangleOriented(section, i0, i1, i2);
			AddTriangleOriented(section, i1, i3, i2);
		}
	}

	ComputeTangents(section);
	return section;
}


// ============================================================
//  基本形状
// ============================================================

FProceduralMeshSection FProceduralMeshBuilder::CreateBox(const XMFLOAT3& HalfExtent, const XMFLOAT2& UVScale)
{
	FProceduralMeshSection section;
	section.Vertices.reserve(24);
	section.Indices.reserve(36);

	// 面ごとの (法線 N, 接線 T)。従法線 B = cross(N, T) が
	// テクスチャの +V 方向 (側面は -Y = 下向き) になるよう T を選ぶ
	struct FFace { XMFLOAT3 N; XMFLOAT3 T; };
	const FFace faces[6] =
	{
		{ {  0.0f,  0.0f,  1.0f }, { -1.0f,  0.0f,  0.0f } },	// +Z
		{ {  0.0f,  0.0f, -1.0f }, {  1.0f,  0.0f,  0.0f } },	// -Z
		{ {  1.0f,  0.0f,  0.0f }, {  0.0f,  0.0f,  1.0f } },	// +X
		{ { -1.0f,  0.0f,  0.0f }, {  0.0f,  0.0f, -1.0f } },	// -X
		{ {  0.0f,  1.0f,  0.0f }, {  1.0f,  0.0f,  0.0f } },	// +Y
		{ {  0.0f, -1.0f,  0.0f }, {  1.0f,  0.0f,  0.0f } },	// -Y
	};

	const XMVECTOR halfExtent = Load(HalfExtent);

	for (const FFace& face : faces)
	{
		const XMVECTOR n = Load(face.N);
		const XMVECTOR t = Load(face.T);
		const XMVECTOR b = XMVector3Cross(n, t);

		// 各軸方向の半幅 (軸の絶対値と HalfExtent の内積)
		const float en = XMVectorGetX(XMVector3Dot(XMVectorAbs(n), halfExtent));
		const float et = XMVectorGetX(XMVector3Dot(XMVectorAbs(t), halfExtent));
		const float eb = XMVectorGetX(XMVector3Dot(XMVectorAbs(b), halfExtent));

		const unsigned int base = static_cast<unsigned int>(section.Vertices.size());

		for (unsigned int iv = 0; iv < 2; ++iv)
		{
			for (unsigned int iu = 0; iu < 2; ++iu)
			{
				const float su = (iu == 0) ? -1.0f : 1.0f;
				const float sv = (iv == 0) ? -1.0f : 1.0f;

				XMVECTOR p = XMVectorScale(n, en);
				p = XMVectorAdd(p, XMVectorScale(t, su * et));
				p = XMVectorAdd(p, XMVectorScale(b, sv * eb));

				VERTEX_3D vertex = MakeVertex(Store(p), face.N,
					{ static_cast<float>(iu) * UVScale.x, static_cast<float>(iv) * UVScale.y });
				vertex.Tangent = face.T;
				section.Vertices.push_back(vertex);
			}
		}

		AddTriangleOriented(section, base + 0, base + 1, base + 2);
		AddTriangleOriented(section, base + 1, base + 3, base + 2);
	}

	return section;
}

FProceduralMeshSection FProceduralMeshBuilder::CreatePlane(float Width, float Depth,
	unsigned int SubdivisionsX, unsigned int SubdivisionsZ, const XMFLOAT2& UVScale)
{
	// U = +X, V = -Z (AField の地面クアッドと同じ向き)
	return CreateParametricSurface(
		[=](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
		{
			OutPosition = { -Width * 0.5f + u * Width, 0.0f, Depth * 0.5f - v * Depth };
			OutNormal = { 0.0f, 1.0f, 0.0f };
		},
		SubdivisionsX, SubdivisionsZ, UVScale);
}

FProceduralMeshSection FProceduralMeshBuilder::CreateSphere(float Radius, unsigned int Slices, unsigned int Stacks)
{
	// u = 経度 (phi / 2pi), v = 緯度 (theta / pi、北極 = 0)
	return CreateParametricSurface(
		[=](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
		{
			const float phi = u * PM_TWO_PI;
			const float theta = v * PM_PI;
			const float sinTheta = sinf(theta);

			OutNormal = { sinTheta * cosf(phi), cosf(theta), sinTheta * sinf(phi) };
			OutPosition = { OutNormal.x * Radius, OutNormal.y * Radius, OutNormal.z * Radius };
		},
		(Slices < 3) ? 3 : Slices, (Stacks < 2) ? 2 : Stacks);
}

FProceduralMeshSection FProceduralMeshBuilder::CreateIcoSphere(float Radius, unsigned int Subdivisions)
{
	// ---- 正二十面体 ----
	const float t = (1.0f + sqrtf(5.0f)) * 0.5f;

	std::vector<XMFLOAT3> positions =
	{
		{ -1.0f,  t, 0.0f }, {  1.0f,  t, 0.0f }, { -1.0f, -t, 0.0f }, {  1.0f, -t, 0.0f },
		{ 0.0f, -1.0f,  t }, { 0.0f,  1.0f,  t }, { 0.0f, -1.0f, -t }, { 0.0f,  1.0f, -t },
		{  t, 0.0f, -1.0f }, {  t, 0.0f,  1.0f }, { -t, 0.0f, -1.0f }, { -t, 0.0f,  1.0f },
	};
	for (XMFLOAT3& p : positions)
	{
		p = Normalize(p);
	}

	std::vector<unsigned int> faces =
	{
		0, 11, 5,   0, 5, 1,    0, 1, 7,    0, 7, 10,   0, 10, 11,
		1, 5, 9,    5, 11, 4,   11, 10, 2,  10, 7, 6,   7, 1, 8,
		3, 9, 4,    3, 4, 2,    3, 2, 6,    3, 6, 8,    3, 8, 9,
		4, 9, 5,    2, 4, 11,   6, 2, 10,   8, 6, 7,    9, 8, 1,
	};

	// ---- 中点分割 ----
	for (unsigned int level = 0; level < Subdivisions; ++level)
	{
		std::unordered_map<unsigned long long, unsigned int> midpointCache;

		auto GetMidpoint = [&](unsigned int a, unsigned int b) -> unsigned int
			{
				const unsigned long long key =
					(static_cast<unsigned long long>((a < b) ? a : b) << 32) | static_cast<unsigned long long>((a < b) ? b : a);

				auto it = midpointCache.find(key);
				if (it != midpointCache.end())
				{
					return it->second;
				}

				const XMFLOAT3& pa = positions[a];
				const XMFLOAT3& pb = positions[b];
				XMFLOAT3 mid{ (pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f, (pa.z + pb.z) * 0.5f };
				positions.push_back(Normalize(mid));

				const unsigned int index = static_cast<unsigned int>(positions.size() - 1);
				midpointCache.emplace(key, index);
				return index;
			};

		std::vector<unsigned int> refined;
		refined.reserve(faces.size() * 4);

		for (size_t i = 0; i + 2 < faces.size(); i += 3)
		{
			const unsigned int a = faces[i];
			const unsigned int b = faces[i + 1];
			const unsigned int c = faces[i + 2];
			const unsigned int ab = GetMidpoint(a, b);
			const unsigned int bc = GetMidpoint(b, c);
			const unsigned int ca = GetMidpoint(c, a);

			const unsigned int quad[12] = { a, ab, ca,  b, bc, ab,  c, ca, bc,  ab, bc, ca };
			refined.insert(refined.end(), quad, quad + 12);
		}
		faces.swap(refined);
	}

	// ---- 頂点 (法線 = 位置方向、UV = 球面マッピング) ----
	FProceduralMeshSection section;
	section.Vertices.reserve(positions.size());

	auto SphericalUV = [](const XMFLOAT3& N) -> XMFLOAT2
		{
			float u = 0.5f + atan2f(N.z, N.x) / PM_TWO_PI;
			if (u < 0.0f) u += 1.0f;
			const float y = (N.y > 1.0f) ? 1.0f : ((N.y < -1.0f) ? -1.0f : N.y);
			const float v = acosf(y) / PM_PI;
			return { u, v };
		};

	for (const XMFLOAT3& n : positions)
	{
		section.Vertices.push_back(MakeVertex({ n.x * Radius, n.y * Radius, n.z * Radius }, n, SphericalUV(n)));
	}

	// ---- UV 継ぎ目の修正 ----
	// u が 1 -> 0 へ巻き戻る三角形は、u の小さい側の頂点を u + 1 で複製する
	const size_t sharedVertexCount = section.Vertices.size();
	for (size_t i = 0; i + 2 < faces.size(); i += 3)
	{
		unsigned int* tri = &faces[i];

		// 極 (u が不定) は継ぎ目判定から除く
		float uMin = 2.0f;
		float uMax = -1.0f;
		for (int k = 0; k < 3; ++k)
		{
			const VERTEX_3D& v = section.Vertices[tri[k]];
			if (fabsf(v.Normal.y) > 0.9999f) continue;
			uMin = fminf(uMin, v.TexCoord.x);
			uMax = fmaxf(uMax, v.TexCoord.x);
		}

		if (uMax - uMin > 0.5f)
		{
			for (int k = 0; k < 3; ++k)
			{
				VERTEX_3D& v = section.Vertices[tri[k]];
				if (fabsf(v.Normal.y) > 0.9999f) continue;
				if (v.TexCoord.x < 0.5f)
				{
					VERTEX_3D duplicated = v;
					duplicated.TexCoord.x += 1.0f;
					section.Vertices.push_back(duplicated);
					tri[k] = static_cast<unsigned int>(section.Vertices.size() - 1);
				}
			}
		}
	}

	// ---- 極の修正 ----
	// 極の頂点は u が不定なので、隣接三角形ごとに複製して残り 2 頂点の
	// u の平均を与える (接線のハンドネスが三角形ごとに一貫する)
	for (size_t i = 0; i + 2 < faces.size(); i += 3)
	{
		unsigned int* tri = &faces[i];
		for (int k = 0; k < 3; ++k)
		{
			if (tri[k] >= sharedVertexCount) continue;	// 既に複製済み
			const VERTEX_3D& pole = section.Vertices[tri[k]];
			if (fabsf(pole.Normal.y) <= 0.9999f) continue;

			const float uA = section.Vertices[tri[(k + 1) % 3]].TexCoord.x;
			const float uB = section.Vertices[tri[(k + 2) % 3]].TexCoord.x;

			VERTEX_3D duplicated = pole;
			duplicated.TexCoord.x = (uA + uB) * 0.5f;
			section.Vertices.push_back(duplicated);
			tri[k] = static_cast<unsigned int>(section.Vertices.size() - 1);
		}
	}

	section.Indices.reserve(faces.size());
	for (size_t i = 0; i + 2 < faces.size(); i += 3)
	{
		AddTriangleOriented(section, faces[i], faces[i + 1], faces[i + 2]);
	}

	ComputeTangents(section);
	return section;
}

FProceduralMeshSection FProceduralMeshBuilder::CreateCylinder(float BottomRadius, float TopRadius, float Height,
	unsigned int Slices, unsigned int Stacks, bool bCaps)
{
	const unsigned int slices = (Slices < 3) ? 3 : Slices;
	const float halfHeight = Height * 0.5f;

	// ---- 側面 (u = 周方向, v = 上 -> 下) ----
	// 円錐台の法線は (cos, (rb - rt) / h, sin) を正規化したもの
	FProceduralMeshSection section = CreateParametricSurface(
		[=](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
		{
			const float phi = u * PM_TWO_PI;
			const float c = cosf(phi);
			const float s = sinf(phi);
			const float radius = TopRadius + (BottomRadius - TopRadius) * v;

			OutPosition = { radius * c, halfHeight - v * Height, radius * s };
			OutNormal = { c, (Height > 0.0f) ? (BottomRadius - TopRadius) / Height : 0.0f, s };
		},
		slices, (Stacks < 1) ? 1 : Stacks);

	if (!bCaps)
	{
		return section;
	}

	// ---- キャップ (扇形) ----
	// 上面: U = +X, V = -Z / 下面: U = +X, V = +Z (B = cross(N, T) が +V になる向き)
	auto AddCap = [&](float Radius, float Y, bool bTop)
		{
			if (Radius <= 0.0f) return;

			FProceduralMeshSection cap;
			const XMFLOAT3 normal{ 0.0f, bTop ? 1.0f : -1.0f, 0.0f };
			const float vSign = bTop ? -1.0f : 1.0f;

			cap.Vertices.push_back(MakeVertex({ 0.0f, Y, 0.0f }, normal, { 0.5f, 0.5f }));
			for (unsigned int i = 0; i <= slices; ++i)
			{
				const float phi = static_cast<float>(i) / static_cast<float>(slices) * PM_TWO_PI;
				const float c = cosf(phi);
				const float s = sinf(phi);
				cap.Vertices.push_back(MakeVertex({ Radius * c, Y, Radius * s }, normal,
					{ 0.5f + 0.5f * c, 0.5f + 0.5f * vSign * s }));
			}
			for (unsigned int i = 0; i < slices; ++i)
			{
				AddTriangleOriented(cap, 0, 1 + i, 2 + i);
			}

			ComputeTangents(cap);
			Append(section, cap);
		};

	AddCap(TopRadius, halfHeight, true);
	AddCap(BottomRadius, -halfHeight, false);

	return section;
}

FProceduralMeshSection FProceduralMeshBuilder::CreateCone(float Radius, float Height, unsigned int Slices, bool bCap)
{
	return CreateCylinder(Radius, 0.0f, Height, Slices, 1, bCap);
}

FProceduralMeshSection FProceduralMeshBuilder::CreateTorus(float MajorRadius, float MinorRadius,
	unsigned int MajorSegments, unsigned int MinorSegments)
{
	// u = リング周方向, v = 管周方向 (dP/dV = cross(N, dP/dU) になるよう負方向に回す)
	return CreateParametricSurface(
		[=](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
		{
			const float a = u * PM_TWO_PI;
			const float b = -v * PM_TWO_PI;
			const float ca = cosf(a);
			const float sa = sinf(a);
			const float cb = cosf(b);
			const float sb = sinf(b);

			OutNormal = { ca * cb, sb, sa * cb };
			OutPosition = {
				MajorRadius * ca + MinorRadius * OutNormal.x,
				MinorRadius * OutNormal.y,
				MajorRadius * sa + MinorRadius * OutNormal.z };
		},
		(MajorSegments < 3) ? 3 : MajorSegments, (MinorSegments < 3) ? 3 : MinorSegments);
}

FProceduralMeshSection FProceduralMeshBuilder::CreateCapsule(float Radius, float HalfHeight,
	unsigned int Slices, unsigned int HemisphereStacks)
{
	const unsigned int slices = (Slices < 3) ? 3 : Slices;
	const unsigned int stacks = (HemisphereStacks < 1) ? 1 : HemisphereStacks;

	// V は弧長比で割り当てる (上半球 -> 円柱 -> 下半球)
	const float arcLength = PM_PI * Radius * 0.5f;
	const float totalLength = arcLength * 2.0f + HalfHeight * 2.0f;
	const float vHemisphere = (totalLength > 0.0f) ? arcLength / totalLength : 0.25f;
	const float vCylinder = 1.0f - vHemisphere * 2.0f;

	auto Hemisphere = [=](float YOffset, float ThetaStart) -> FSurfaceFunc
		{
			return [=](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
				{
					const float phi = u * PM_TWO_PI;
					const float theta = ThetaStart + v * PM_PI * 0.5f;
					const float sinTheta = sinf(theta);
					OutNormal = { sinTheta * cosf(phi), cosf(theta), sinTheta * sinf(phi) };
					OutPosition = { OutNormal.x * Radius, YOffset + OutNormal.y * Radius, OutNormal.z * Radius };
				};
		};

	// 上半球 (theta 0 -> pi/2)
	FProceduralMeshSection section = CreateParametricSurface(Hemisphere(HalfHeight, 0.0f),
		slices, stacks, { 1.0f, vHemisphere });

	// 円柱部
	if (HalfHeight > 0.0f)
	{
		FProceduralMeshSection side = CreateParametricSurface(
			[=](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
			{
				const float phi = u * PM_TWO_PI;
				const float c = cosf(phi);
				const float s = sinf(phi);
				OutNormal = { c, 0.0f, s };
				OutPosition = { Radius * c, HalfHeight - v * HalfHeight * 2.0f, Radius * s };
			},
			slices, 1, { 1.0f, vCylinder });
		for (VERTEX_3D& v : side.Vertices) v.TexCoord.y += vHemisphere;
		Append(section, side);
	}

	// 下半球 (theta pi/2 -> pi)
	FProceduralMeshSection bottom = CreateParametricSurface(Hemisphere(-HalfHeight, PM_PI * 0.5f),
		slices, stacks, { 1.0f, vHemisphere });
	for (VERTEX_3D& v : bottom.Vertices) v.TexCoord.y += vHemisphere + vCylinder;
	Append(section, bottom);

	return section;
}


// ============================================================
//  ノイズベース
// ============================================================

void FProceduralTerrainParams::Sanitize()
{
	auto ClampF = [](float& V, float Lo, float Hi) { V = (V < Lo) ? Lo : (V > Hi) ? Hi : V; };
	auto ClampU = [](unsigned int& V, unsigned int Lo, unsigned int Hi) { V = (V < Lo) ? Lo : (V > Hi) ? Hi : V; };

	if (!(Width > 0.0f))  Width = 1.0f;		// NaN も含めて正の値へ
	if (!(Depth > 0.0f))  Depth = 1.0f;
	ClampF(Width, 1.0f, 100000.0f);
	ClampF(Depth, 1.0f, 100000.0f);
	ClampU(SubdivisionsX, 1u, MaxSubdivisions);
	ClampU(SubdivisionsZ, 1u, MaxSubdivisions);
	if (!(HeightScale == HeightScale)) HeightScale = 0.0f;
	if (!(Frequency >= 0.0f)) Frequency = 0.0f;
	ClampU(Octaves, 1u, MaxOctaves);
	ClampF(Lacunarity, 1.0f, 8.0f);
	ClampF(Persistence, 0.0f, 1.0f);
	if (!(NoiseOffset.x == NoiseOffset.x)) NoiseOffset.x = 0.0f;
	if (!(NoiseOffset.y == NoiseOffset.y)) NoiseOffset.y = 0.0f;
	if (!(UVTiling.x > 0.0f)) UVTiling.x = 1.0f;
	if (!(UVTiling.y > 0.0f)) UVTiling.y = 1.0f;
	if (!(FlatRadius >= 0.0f)) FlatRadius = 0.0f;
	if (!(FlatFalloff >= 0.0f)) FlatFalloff = 0.0f;

	// v2
	if (!(WarpStrength >= 0.0f)) WarpStrength = 0.0f;
	ClampF(WarpStrength, 0.0f, 10.0f);
	if (!(WarpScale > 0.0f)) WarpScale = 0.5f;
	ClampF(WarpScale, 0.01f, 10.0f);
	if (!(RidgeHeight == RidgeHeight)) RidgeHeight = 0.0f;
	if (!(RidgeFrequency >= 0.0f)) RidgeFrequency = 0.0f;
	ClampU(RidgeOctaves, 1u, MaxOctaves);
	if (!(RidgeMaskFrequency >= 0.0f)) RidgeMaskFrequency = 0.0f;
	if (!(RidgeMaskThreshold == RidgeMaskThreshold)) RidgeMaskThreshold = 0.0f;
	ClampF(RidgeMaskThreshold, -1.5f, 1.5f);
	if (!(RidgeMaskSoftness >= 0.0f)) RidgeMaskSoftness = 0.0f;
	ClampF(RidgeMaskSoftness, 0.0f, 2.0f);
	if (!(TerraceHeight >= 0.0f)) TerraceHeight = 0.0f;
	if (!(TerraceSharpness == TerraceSharpness)) TerraceSharpness = 0.7f;
	ClampF(TerraceSharpness, 0.0f, 1.0f);
	ClampU(ErosionDroplets, 0u, MaxErosionDroplets);
	if (!(ErosionStrength >= 0.0f)) ErosionStrength = 0.0f;
	ClampF(ErosionStrength, 0.0f, 1.0f);
	ClampU(ErosionRadius, 1u, MaxErosionRadius);

	// v5
	if (!(RidgeBaseline >= 0.0f)) RidgeBaseline = 0.0f;
	ClampF(RidgeBaseline, 0.0f, 0.95f);
	if (!(ValleyFlattening >= 0.0f)) ValleyFlattening = 0.0f;
	ClampF(ValleyFlattening, 0.0f, 3.0f);
	if (!(FlatIrregularity >= 0.0f)) FlatIrregularity = 0.0f;
	ClampF(FlatIrregularity, 0.0f, 2.0f);
	if (!(DetailHeight >= 0.0f)) DetailHeight = 0.0f;
	ClampF(DetailHeight, 0.0f, 50.0f);
	if (!(DetailFrequency >= 0.0f)) DetailFrequency = 0.0f;
	ClampF(DetailFrequency, 0.0f, 10.0f);
	ClampU(DetailOctaves, 1u, MaxOctaves);
	if (!(DetailSlopeBias >= 0.0f)) DetailSlopeBias = 0.0f;
	ClampF(DetailSlopeBias, 0.0f, 1.0f);
	ClampU(ThermalIterations, 0u, MaxThermalIterations);
	if (!(TalusAngle == TalusAngle)) TalusAngle = 35.0f;
	ClampF(TalusAngle, 5.0f, 89.0f);
	if (!(ThermalRate >= 0.0f)) ThermalRate = 0.0f;
	ClampF(ThermalRate, 0.0f, 1.0f);
	if (!(FlowThreshold >= 1.0f)) FlowThreshold = 1.0f;
	ClampF(FlowThreshold, 1.0f, 1.0e6f);
	if (!(FlowCarveDepth >= 0.0f)) FlowCarveDepth = 0.0f;
	ClampF(FlowCarveDepth, 0.0f, 100.0f);
	if (!(FlowSandAmount >= 0.0f)) FlowSandAmount = 0.0f;
	ClampF(FlowSandAmount, 0.0f, 1.0f);

	// v3
	if (!(RockSlopeStart == RockSlopeStart)) RockSlopeStart = 14.0f;
	if (!(RockSlopeEnd == RockSlopeEnd)) RockSlopeEnd = 24.0f;
	ClampF(RockSlopeStart, 0.0f, 90.0f);
	ClampF(RockSlopeEnd, RockSlopeStart, 90.0f);
	if (!(SandHeightStart == SandHeightStart)) SandHeightStart = -1.0f;
	if (!(SandHeightEnd == SandHeightEnd)) SandHeightEnd = -0.2f;
	ClampF(SandHeightStart, -1000.0f, 1000.0f);
	ClampF(SandHeightEnd, SandHeightStart, 1000.0f);
	if (!(LayerNoiseFrequency >= 0.0f)) LayerNoiseFrequency = 0.0f;
	ClampF(LayerNoiseFrequency, 0.0f, 10.0f);
	if (!(LayerNoiseAmount >= 0.0f)) LayerNoiseAmount = 0.0f;
	ClampF(LayerNoiseAmount, 0.0f, 2.0f);
	auto ClampF3 = [&](XMFLOAT3& V, float Lo, float Hi, float Default)
		{
			if (!(V.x == V.x)) V.x = Default; if (!(V.y == V.y)) V.y = Default; if (!(V.z == V.z)) V.z = Default;
			ClampF(V.x, Lo, Hi); ClampF(V.y, Lo, Hi); ClampF(V.z, Lo, Hi);
		};
	ClampF3(LayerTiling, 0.001f, 1000.0f, 1.0f);
	ClampF3(LayerRoughness, 0.0f, 1.0f, 0.85f);
	if (!(LayerBlendSharpness == LayerBlendSharpness)) LayerBlendSharpness = 4.0f;
	ClampF(LayerBlendSharpness, 1.0f, 16.0f);
	if (!(LayerNormalStrength == LayerNormalStrength)) LayerNormalStrength = 1.0f;
	ClampF(LayerNormalStrength, 0.0f, 4.0f);

	// v4: チャンクは格子より多くできない (1 チャンク最低 1 クアッド)
	ClampU(ChunksX, 1u, MaxChunksPerAxis);
	ClampU(ChunksZ, 1u, MaxChunksPerAxis);
	if (ChunksX > SubdivisionsX) ChunksX = SubdivisionsX;
	if (ChunksZ > SubdivisionsZ) ChunksZ = SubdivisionsZ;
	ClampU(NumLODs, 1u, MaxLODs);
	if (!(SkirtDepth >= 0.0f)) SkirtDepth = 0.0f;
	ClampF(SkirtDepth, 0.0f, 1000.0f);
	if (!(LOD0Distance > 0.0f)) LOD0Distance = 60.0f;
	ClampF(LOD0Distance, 1.0f, 100000.0f);
	if (!(LODDistanceFactor >= 1.0f)) LODDistanceFactor = 2.0f;
	ClampF(LODDistanceFactor, 1.0f, 16.0f);
	if (ForceLOD < -1) ForceLOD = -1;
	if (ForceLOD >= static_cast<int>(NumLODs)) ForceLOD = static_cast<int>(NumLODs) - 1;
}

unsigned long long FProceduralTerrainParams::ComputeHash() const
{
	// FNV-1a 64bit (FProceduralTreeParams::ComputeHash と同じ規約)
	unsigned long long hash = 14695981039346656037ULL;
	auto Mix = [&hash](const void* Data, size_t Size)
		{
			const unsigned char* bytes = static_cast<const unsigned char*>(Data);
			for (size_t i = 0; i < Size; ++i)
			{
				hash ^= bytes[i];
				hash *= 1099511628211ULL;
			}
		};
	auto MixF = [&Mix](float V) { Mix(&V, sizeof(V)); };
	auto MixU = [&Mix](unsigned int V) { Mix(&V, sizeof(V)); };

	MixU(GeneratorVersion);
	MixF(Width);
	MixF(Depth);
	MixU(SubdivisionsX);
	MixU(SubdivisionsZ);
	MixF(HeightScale);
	MixF(Frequency);
	MixU(Octaves);
	MixF(Lacunarity);
	MixF(Persistence);
	MixU(Seed);
	MixF(NoiseOffset.x);
	MixF(NoiseOffset.y);
	MixF(UVTiling.x);
	MixF(UVTiling.y);
	MixF(FlatRadius);
	MixF(FlatFalloff);

	// v2
	MixF(WarpStrength);
	MixF(WarpScale);
	MixF(RidgeHeight);
	MixF(RidgeFrequency);
	MixU(RidgeOctaves);
	MixF(RidgeMaskFrequency);
	MixF(RidgeMaskThreshold);
	MixF(RidgeMaskSoftness);
	MixF(TerraceHeight);
	MixF(TerraceSharpness);
	MixU(ErosionDroplets);
	MixF(ErosionStrength);
	MixU(ErosionRadius);

	// v5
	MixF(RidgeBaseline);
	MixF(ValleyFlattening);
	MixF(FlatIrregularity);
	MixF(DetailHeight);
	MixF(DetailFrequency);
	MixU(DetailOctaves);
	MixF(DetailSlopeBias);
	MixU(ThermalIterations);
	MixF(TalusAngle);
	MixF(ThermalRate);
	MixF(FlowThreshold);
	MixF(FlowCarveDepth);
	MixF(FlowSandAmount);

	// v3 (LayerTiling / LayerRoughness / LayerBlendSharpness / LayerNormalStrength は描画のみなので混ぜない)
	MixU(bLayerBlend ? 1u : 0u);
	if (bLayerBlend)
	{
		MixF(RockSlopeStart);
		MixF(RockSlopeEnd);
		MixF(SandHeightStart);
		MixF(SandHeightEnd);
		MixF(LayerNoiseFrequency);
		MixF(LayerNoiseAmount);
	}

	MixU(bColorByHeight ? 1u : 0u);
	if (bColorByHeight)
	{
		Mix(&LowColor, sizeof(LowColor));
		Mix(&HighColor, sizeof(HighColor));
	}

	// v4 (LOD0Distance / LODDistanceFactor / ForceLOD は描画のみなので混ぜない)
	MixU(ChunksX);
	MixU(ChunksZ);
	MixU(NumLODs);
	MixF(SkirtDepth);
	return hash;
}

namespace
{
	inline float Saturate(float V) { return (V < 0.0f) ? 0.0f : (V > 1.0f) ? 1.0f : V; }
	inline float SmoothStep01(float t) { t = Saturate(t); return t * t * (3.0f - 2.0f * t); }

	// 平坦化マスク: 半径 FlatRadius 内は 0、そこから FlatFalloff の幅で smoothstep により 1 へ
	// (FlatRadius = 0 なら常に 1)。v5: FlatIrregularity > 0 なら半径を方位ごとに fBm で
	// [FlatRadius, FlatRadius x (1 + FlatIrregularity)] に伸ばす (外側へだけなので中の小物は平地のまま)
	inline float TerrainFlatMask(const FProceduralTerrainParams& Params, const FProceduralNoise& Noise, float X, float Z)
	{
		if (Params.FlatRadius <= 0.0f)
			return 1.0f;
		const float r = sqrtf(X * X + Z * Z);
		float radius = Params.FlatRadius;
		if (Params.FlatIrregularity > 0.0f && r > 1.0e-3f)
		{
			// 方位を単位円上の点にしてノイズを引く (角度で周期的になる)。lobes = 周回あたりの起伏の数の目安
			const float lobes = 2.0f;
			const float n = Noise.FBM2D(X / r * lobes + 41.0f, Z / r * lobes + 13.0f, 3, 2.0f, 0.5f);	// ~[-1, 1]
			radius *= 1.0f + Params.FlatIrregularity * (0.5f + 0.5f * n);
		}
		const float falloff = fmaxf(Params.FlatFalloff, 1.0e-3f);
		return SmoothStep01((r - radius) / falloff);
	}

	// 決定的な乱数 (PCG32)。水食の雨粒の初期位置用。標準の分布クラスは処理系依存なので使わない
	struct FPcg32
	{
		unsigned long long State;
		unsigned long long Inc;

		explicit FPcg32(unsigned int Seed)
			: State(0), Inc((static_cast<unsigned long long>(Seed) << 1u) | 1u)
		{
			Next();
			State += 0x853c49e6748fea9bULL + Seed;
			Next();
		}

		unsigned int Next()
		{
			const unsigned long long old = State;
			State = old * 6364136223846793005ULL + Inc;
			const unsigned int xorshifted = static_cast<unsigned int>(((old >> 18u) ^ old) >> 27u);
			const unsigned int rot = static_cast<unsigned int>(old >> 59u);
			return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
		}

		float NextFloat01() { return static_cast<float>(Next() >> 8) * (1.0f / 16777216.0f); }	// [0, 1)
	};
}

float FProceduralMeshBuilder::EvaluateTerrainHeight(const FProceduralNoise& Noise, const FProceduralTerrainParams& Params, float X, float Z)
{
	// ノイズ空間の座標 (1 セル = 1 / Frequency m)
	float nx = (X + Params.NoiseOffset.x) * Params.Frequency;
	float nz = (Z + Params.NoiseOffset.y) * Params.Frequency;

	// ---- ドメインワーピング: 座標を低周波 fBm で曲げる (2 成分は格子をずらした別のスライス) ----
	if (Params.WarpStrength > 0.0f)
	{
		const float wx = nx * Params.WarpScale;
		const float wz = nz * Params.WarpScale;
		const float ox = Noise.FBM2D(wx + 5.2f, wz + 1.3f, 3, 2.0f, 0.5f);
		const float oz = Noise.FBM2D(wx + 17.8f, wz + 9.2f, 3, 2.0f, 0.5f);
		nx += Params.WarpStrength * ox;
		nz += Params.WarpStrength * oz;
	}

	// ---- 丘: fBm [-1, 1] x HeightScale ----
	float h = Noise.FBM2D(nx, nz, Params.Octaves, Params.Lacunarity, Params.Persistence) * Params.HeightScale;

	// ---- 尾根: リッジマルチフラクタル [0, 1] x RidgeHeight x 山地マスク ----
	// 尾根の周波数は基本 Frequency と独立 (RidgeFrequency)。ワープ後の座標を Frequency で割って
	// メートルへ戻してから掛けるので、丘と同じ歪みを受ける
	if (Params.RidgeHeight != 0.0f && Params.RidgeFrequency > 0.0f)
	{
		const float invFreq = (Params.Frequency > 0.0f) ? 1.0f / Params.Frequency : 0.0f;
		const float mx = nx * invFreq;	// ワープ済みのメートル座標
		const float mz = nz * invFreq;

		float mask = 1.0f;
		if (Params.RidgeMaskFrequency > 0.0f)
		{
			const float m = Noise.FBM2D(mx * Params.RidgeMaskFrequency + 31.7f, mz * Params.RidgeMaskFrequency + 11.1f, 3, 2.0f, 0.5f);
			const float soft = fmaxf(Params.RidgeMaskSoftness, 1.0e-3f);
			mask = SmoothStep01((m - (Params.RidgeMaskThreshold - soft)) / (2.0f * soft));
		}
		if (mask > 0.0f)
		{
			float ridge = Noise.Ridged2D(mx * Params.RidgeFrequency + 3.1f, mz * Params.RidgeFrequency + 7.7f,
				Params.RidgeOctaves, 2.0f, 0.5f);
			// v5: ベースラインを引いて稜線だけを立てる (平均 ~0.6 の持ち上がりを消す)
			if (Params.RidgeBaseline > 0.0f)
			{
				ridge = fmaxf(ridge - Params.RidgeBaseline, 0.0f) / (1.0f - Params.RidgeBaseline);
			}
			h += ridge * Params.RidgeHeight * mask;
		}
	}

	// ---- v5: 谷の平坦化。|h| を丘の振幅 (HeightScale) で正規化し、それ以下の高さに冪を掛ける ----
	// (低い所ほど縮む。HeightScale 以上 = 尾根の峰はそのまま)
	if (Params.ValleyFlattening > 0.0f)
	{
		const float H = fmaxf(fabsf(Params.HeightScale), 1.0e-3f);
		const float a = fabsf(h) / H;
		if (a < 1.0f)
		{
			const float shaped = powf(a, 1.0f + Params.ValleyFlattening) * H;
			h = (h < 0.0f) ? -shaped : shaped;
		}
	}

	// ---- テラス: TerraceHeight ごとの段。段内の補間を Sharpness で急峻にする ----
	if (Params.TerraceHeight > 0.0f && Params.TerraceSharpness > 0.0f)
	{
		const float step = Params.TerraceHeight;
		const float level = floorf(h / step);
		const float f = h / step - level;	// [0, 1)
		const float k = 1.0f + Params.TerraceSharpness * 15.0f;	// 1 = 線形、16 = ほぼ垂直
		const float s = (f < 0.5f) ? 0.5f * powf(2.0f * f, k) : 1.0f - 0.5f * powf(2.0f * (1.0f - f), k);
		h = (level + s) * step;
	}

	return h * TerrainFlatMask(Params, Noise, X, Z);
}

void FProceduralMeshBuilder::ThermalErodeHeightmap(std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
	float CellSize, unsigned int Iterations, float TalusAngleDeg, float Rate)
{
	if (Iterations == 0 || Rate <= 0.0f || Columns < 3 || Rows < 3 || Heights.size() != static_cast<size_t>(Columns) * Rows || CellSize <= 0.0f)
		return;

	// 安息角を超える高低差 (直交 / 対角)
	const float talus = tanf(TalusAngleDeg * (PM_PI / 180.0f)) * CellSize;
	const float talusDiag = talus * 1.41421356f;
	const int cols = static_cast<int>(Columns);
	const int rows = static_cast<int>(Rows);
	static const int dx8[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
	static const int dy8[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

	std::vector<float> delta(Heights.size());
	for (unsigned int it = 0; it < Iterations; ++it)
	{
		std::fill(delta.begin(), delta.end(), 0.0f);
		for (int y = 0; y < rows; ++y)
		{
			for (int x = 0; x < cols; ++x)
			{
				const float h = Heights[static_cast<size_t>(y) * Columns + x];
				// 超過分の合計と最大 (同時に複数の隣へ崩す: 超過に比例して配分し、合計は最大超過の Rate / 2 まで)
				float excess[8];
				float sum = 0.0f, maxExcess = 0.0f;
				for (int k = 0; k < 8; ++k)
				{
					excess[k] = 0.0f;
					const int nx = x + dx8[k], ny = y + dy8[k];
					if (nx < 0 || nx >= cols || ny < 0 || ny >= rows) continue;
					const float d = h - Heights[static_cast<size_t>(ny) * Columns + nx];
					const float limit = (dx8[k] != 0 && dy8[k] != 0) ? talusDiag : talus;
					if (d > limit) { excess[k] = d - limit; sum += excess[k]; maxExcess = fmaxf(maxExcess, excess[k]); }
				}
				if (sum <= 0.0f) continue;
				const float move = maxExcess * 0.5f * Rate;	// 2 で割るのは両側が同時に動くため (発振防止)
				delta[static_cast<size_t>(y) * Columns + x] -= move;
				for (int k = 0; k < 8; ++k)
				{
					if (excess[k] <= 0.0f) continue;
					const int nx = x + dx8[k], ny = y + dy8[k];
					delta[static_cast<size_t>(ny) * Columns + nx] += move * (excess[k] / sum);
				}
			}
		}
		for (size_t i = 0; i < Heights.size(); ++i) Heights[i] += delta[i];
	}
}

void FProceduralMeshBuilder::ComputeFlowAccumulation(const std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
	std::vector<float>& OutAccumulation)
{
	OutAccumulation.assign(Heights.size(), 1.0f);
	if (Columns < 3 || Rows < 3 || Heights.size() != static_cast<size_t>(Columns) * Rows)
		return;

	const int cols = static_cast<int>(Columns);
	const int rows = static_cast<int>(Rows);
	static const int dx8[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
	static const int dy8[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

	// 各セルの流出先 (D8: 最急降下。無ければ -1 = 窪地 / 端)
	std::vector<int> target(Heights.size(), -1);
	for (int y = 0; y < rows; ++y)
	{
		for (int x = 0; x < cols; ++x)
		{
			const float h = Heights[static_cast<size_t>(y) * Columns + x];
			float best = 0.0f;
			int bestIdx = -1;
			for (int k = 0; k < 8; ++k)
			{
				const int nx = x + dx8[k], ny = y + dy8[k];
				if (nx < 0 || nx >= cols || ny < 0 || ny >= rows) continue;
				const float d = (h - Heights[static_cast<size_t>(ny) * Columns + nx]) * ((dx8[k] != 0 && dy8[k] != 0) ? 0.70710678f : 1.0f);
				if (d > best) { best = d; bestIdx = ny * cols + nx; }
			}
			target[static_cast<size_t>(y) * Columns + x] = bestIdx;
		}
	}

	// 高い順に流す (各セルは自分より低いセルへしか流れないので 1 パスで確定する)
	std::vector<unsigned int> order(Heights.size());
	for (unsigned int i = 0; i < order.size(); ++i) order[i] = i;
	std::sort(order.begin(), order.end(), [&](unsigned int a, unsigned int b) { return Heights[a] > Heights[b]; });
	for (unsigned int i : order)
	{
		const int t = target[i];
		if (t >= 0) OutAccumulation[static_cast<size_t>(t)] += OutAccumulation[i];
	}
}

void FProceduralMeshBuilder::ErodeHeightmap(std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
	unsigned int Droplets, float Strength, unsigned int Radius, unsigned int Seed)
{
	if (Droplets == 0 || Strength <= 0.0f || Columns < 3 || Rows < 3 || Heights.size() != static_cast<size_t>(Columns) * Rows)
		return;

	// ---- [0, 1] に正規化して処理する (係数が地形の高さ / 格子の縮尺に依らないように) ----
	float minH = Heights[0], maxH = Heights[0];
	for (const float h : Heights) { minH = fminf(minH, h); maxH = fmaxf(maxH, h); }
	const float range = maxH - minH;
	if (range < 1.0e-6f)
		return;
	const float invRange = 1.0f / range;
	for (float& h : Heights) h = (h - minH) * invRange;

	// ---- 係数 (Hans Beyer, 2015 / S. Lague の実装と同じ既定値) ----
	const int   maxLifetime = 30;
	const float inertia = 0.05f;
	const float sedimentCapacityFactor = 4.0f;
	const float minSedimentCapacity = 0.01f;
	const float erodeSpeed = 0.3f * Strength;
	const float depositSpeed = 0.3f * Strength;
	const float evaporateSpeed = 0.01f;
	const float gravity = 4.0f;
	const float initialWater = 1.0f;
	const float initialSpeed = 1.0f;

	// ---- ブラシ (半径 Radius 内のセルと重み。重みは中心からの距離で線形に減らし合計 1) ----
	struct FBrushCell { int dx, dy; float w; };
	std::vector<FBrushCell> brush;
	{
		const int r = static_cast<int>(Radius);
		float sum = 0.0f;
		for (int dy = -r; dy <= r; ++dy)
		{
			for (int dx = -r; dx <= r; ++dx)
			{
				const float d = sqrtf(static_cast<float>(dx * dx + dy * dy));
				if (d <= static_cast<float>(r))
				{
					const float w = 1.0f - d / static_cast<float>(r + 1);
					brush.push_back({ dx, dy, w });
					sum += w;
				}
			}
		}
		for (FBrushCell& c : brush) c.w /= sum;
	}

	const int cols = static_cast<int>(Columns);
	const int rows = static_cast<int>(Rows);
	auto At = [&](int x, int y) -> float& { return Heights[static_cast<size_t>(y) * Columns + x]; };

	// 位置 (float) の高さと勾配 (双線形)
	auto HeightAndGradient = [&](float px, float py, float& OutH, float& OutGx, float& OutGy)
		{
			int x = static_cast<int>(px), y = static_cast<int>(py);
			if (x > cols - 2) x = cols - 2;
			if (y > rows - 2) y = rows - 2;
			const float u = px - static_cast<float>(x), v = py - static_cast<float>(y);
			const float h00 = At(x, y), h10 = At(x + 1, y), h01 = At(x, y + 1), h11 = At(x + 1, y + 1);
			OutGx = (h10 - h00) * (1.0f - v) + (h11 - h01) * v;
			OutGy = (h01 - h00) * (1.0f - u) + (h11 - h10) * u;
			OutH = h00 * (1.0f - u) * (1.0f - v) + h10 * u * (1.0f - v) + h01 * (1.0f - u) * v + h11 * u * v;
		};

	FPcg32 rng(Seed ^ 0x9E3779B9u);

	for (unsigned int i = 0; i < Droplets; ++i)
	{
		float px = rng.NextFloat01() * static_cast<float>(cols - 1);
		float py = rng.NextFloat01() * static_cast<float>(rows - 1);
		float dx = 0.0f, dy = 0.0f;
		float speed = initialSpeed;
		float water = initialWater;
		float sediment = 0.0f;

		for (int life = 0; life < maxLifetime; ++life)
		{
			const int nodeX = static_cast<int>(px);
			const int nodeY = static_cast<int>(py);
			const float cellU = px - static_cast<float>(nodeX);
			const float cellV = py - static_cast<float>(nodeY);

			float h, gx, gy;
			HeightAndGradient(px, py, h, gx, gy);

			// 方向: 慣性と勾配の下り方向の混合
			dx = dx * inertia - gx * (1.0f - inertia);
			dy = dy * inertia - gy * (1.0f - inertia);
			const float len = sqrtf(dx * dx + dy * dy);
			if (len < 1.0e-8f)
			{
				// 平坦: ランダムな向きへ
				const float a = rng.NextFloat01() * 6.2831853f;
				dx = cosf(a); dy = sinf(a);
			}
			else
			{
				dx /= len; dy /= len;
			}
			px += dx;
			py += dy;

			// 地形の外へ出たら終了
			if (px < 0.0f || px >= static_cast<float>(cols - 1) || py < 0.0f || py >= static_cast<float>(rows - 1))
				break;

			float newH, ngx, ngy;
			HeightAndGradient(px, py, newH, ngx, ngy);
			const float deltaH = newH - h;

			// 運べる土砂量: 下りが急で速く、水が多いほど多い
			const float capacity = fmaxf(-deltaH * speed * water * sedimentCapacityFactor, minSedimentCapacity);

			if (sediment > capacity || deltaH > 0.0f)
			{
				// 堆積: 登りなら穴を埋める分だけ、そうでなければ超過分の一部を元のセルの 4 頂点へ双線形に
				const float amount = (deltaH > 0.0f) ? fminf(deltaH, sediment) : (sediment - capacity) * depositSpeed;
				sediment -= amount;
				At(nodeX, nodeY) += amount * (1.0f - cellU) * (1.0f - cellV);
				At(nodeX + 1, nodeY) += amount * cellU * (1.0f - cellV);
				At(nodeX, nodeY + 1) += amount * (1.0f - cellU) * cellV;
				At(nodeX + 1, nodeY + 1) += amount * cellU * cellV;
			}
			else
			{
				// 侵食: 余力の一部をブラシで削る (下った分より深くは削らない)
				const float amount = fminf((capacity - sediment) * erodeSpeed, -deltaH);
				for (const FBrushCell& c : brush)
				{
					const int bx = nodeX + c.dx, by = nodeY + c.dy;
					if (bx < 0 || bx >= cols || by < 0 || by >= rows) continue;
					float& cell = At(bx, by);
					const float erode = fminf(amount * c.w, (cell > 0.0f) ? cell : 0.0f);
					cell -= erode;
					sediment += erode;
				}
			}

			speed = sqrtf(fmaxf(speed * speed + deltaH * gravity, 0.0f));
			water *= (1.0f - evaporateSpeed);
		}
	}

	// ---- 元の単位へ ----
	for (float& h : Heights) h = h * range + minH;
}

void FProceduralMeshBuilder::BuildTerrainHeightmap(const FProceduralTerrainParams& Params, std::vector<float>& OutHeights,
	std::vector<float>* OutFlow)
{
	const FProceduralNoise noise(Params.Seed);

	const unsigned int cols = (Params.SubdivisionsX < 1) ? 1 : Params.SubdivisionsX;	// CreateParametricSurface と同じ丸め
	const unsigned int rows = (Params.SubdivisionsZ < 1) ? 1 : Params.SubdivisionsZ;
	const unsigned int columns = cols + 1;
	const unsigned int rowCount = rows + 1;
	const float cellX = Params.Width / static_cast<float>(cols);
	const float cellZ = Params.Depth / static_cast<float>(rows);

	OutHeights.resize(static_cast<size_t>(columns) * rowCount);
	if (OutFlow) OutFlow->assign(OutHeights.size(), 0.0f);

	// 格子点の座標は CreateParametricSurface と同じ: x = -W/2 + u W, z = D/2 - v D
	auto CellX = [&](unsigned int c) { return -Params.Width * 0.5f + static_cast<float>(c) / static_cast<float>(cols) * Params.Width; };
	auto CellZ = [&](unsigned int r) { return Params.Depth * 0.5f - static_cast<float>(r) / static_cast<float>(rows) * Params.Depth; };
	for (unsigned int r = 0; r < rowCount; ++r)
	{
		const float z = CellZ(r);
		for (unsigned int c = 0; c < columns; ++c)
		{
			OutHeights[static_cast<size_t>(r) * columns + c] = EvaluateTerrainHeight(noise, Params, CellX(c), z);
		}
	}

	// 後処理が何も無ければここまで
	const bool bDetail = Params.DetailHeight > 0.0f && Params.DetailFrequency > 0.0f;
	const bool bHydraulic = Params.ErosionDroplets > 0;
	const bool bThermal = Params.ThermalIterations > 0 && Params.ThermalRate > 0.0f;
	const bool bFlow = Params.FlowCarveDepth > 0.0f || (OutFlow != nullptr && Params.FlowSandAmount > 0.0f);
	if (!bDetail && !bHydraulic && !bThermal && !bFlow)
		return;

	auto At = [&](unsigned int c, unsigned int r) -> float& { return OutHeights[static_cast<size_t>(r) * columns + c]; };

	// ---- v5: 傾斜依存の細部 (格子の勾配は中央差分。平地には乗せない) ----
	if (bDetail)
	{
		std::vector<float> detail(OutHeights.size());
		for (unsigned int r = 0; r < rowCount; ++r)
		{
			const float z = CellZ(r);
			for (unsigned int c = 0; c < columns; ++c)
			{
				const float x = CellX(c);
				const unsigned int c0 = (c > 0) ? c - 1 : c, c1 = (c + 1 < columns) ? c + 1 : c;
				const unsigned int r0 = (r > 0) ? r - 1 : r, r1 = (r + 1 < rowCount) ? r + 1 : r;
				const float gx = (At(c1, r) - At(c0, r)) / (static_cast<float>(c1 - c0) * cellX);
				const float gz = (At(c, r1) - At(c, r0)) / (static_cast<float>(r1 - r0) * cellZ);
				const float slope01 = Saturate(sqrtf(gx * gx + gz * gz) / 0.6f);	// 勾配 0.6 (~31 度) で最大
				const float amp = Params.DetailHeight * ((1.0f - Params.DetailSlopeBias) + Params.DetailSlopeBias * slope01);
				const float n = noise.FBM2D(x * Params.DetailFrequency + 101.0f, z * Params.DetailFrequency + 57.0f,
					Params.DetailOctaves, 2.0f, 0.5f);
				detail[static_cast<size_t>(r) * columns + c] = n * amp * TerrainFlatMask(Params, noise, x, z);
			}
		}
		for (size_t i = 0; i < OutHeights.size(); ++i) OutHeights[i] += detail[i];
	}

	// 水食 (格子の後処理)。雨粒は平坦化済みの地形を流れるので中央の平地は盆地として振る舞う。
	// 堆積が平地に残らないよう、終わった後に平坦化マスクを掛け直す (遷移帯はマスクの 2 乗になるが滑らか)
	if (bHydraulic)
	{
		ErodeHeightmap(OutHeights, columns, rowCount, Params.ErosionDroplets, Params.ErosionStrength, Params.ErosionRadius, Params.Seed);
	}

	// v5: 流量 -> 河道の重み [0, 1] (log スケール、FlowThreshold 以上で立ち上がる) -> 3x3 平滑 4 回 -> 掘り込み。
	// 平野 (勾配 < 8 %) では D8 の流路が格子に沿った直線になるので掘らず、20 % 以上で全量掘る
	if (bFlow)
	{
		std::vector<float> accum;
		ComputeFlowAccumulation(OutHeights, columns, rowCount, accum);
		float maxA = 1.0f;
		for (const float a : accum) maxA = fmaxf(maxA, a);
		const float logT = logf(fmaxf(Params.FlowThreshold, 1.0f));
		const float logMax = logf(maxA);
		std::vector<float> w(accum.size(), 0.0f);
		if (logMax > logT + 1.0e-3f)
		{
			for (size_t i = 0; i < accum.size(); ++i)
			{
				w[i] = Saturate((logf(accum[i]) - logT) / (logMax - logT));
			}
		}
		std::vector<float> tmp(w.size());
		for (int pass = 0; pass < 4; ++pass)
		{
			for (unsigned int r = 0; r < rowCount; ++r)
				for (unsigned int c = 0; c < columns; ++c)
				{
					float sum = 0.0f; int n = 0;
					for (int dz = -1; dz <= 1; ++dz)
						for (int dx = -1; dx <= 1; ++dx)
						{
							const int cc = static_cast<int>(c) + dx, rr = static_cast<int>(r) + dz;
							if (cc < 0 || cc >= static_cast<int>(columns) || rr < 0 || rr >= static_cast<int>(rowCount)) continue;
							sum += w[static_cast<size_t>(rr) * columns + cc]; ++n;
						}
					tmp[static_cast<size_t>(r) * columns + c] = sum / static_cast<float>(n);
				}
			w.swap(tmp);
		}
		// 平滑で下がった最大値を戻す (河道の芯が 1 になるように)
		float maxW = 0.0f;
		for (const float v : w) maxW = fmaxf(maxW, v);
		if (maxW > 1.0e-6f) for (float& v : w) v /= maxW;

		if (Params.FlowCarveDepth > 0.0f)
		{
			for (unsigned int r = 0; r < rowCount; ++r)
				for (unsigned int c = 0; c < columns; ++c)
				{
					const unsigned int c0 = (c > 0) ? c - 1 : c, c1 = (c + 1 < columns) ? c + 1 : c;
					const unsigned int r0 = (r > 0) ? r - 1 : r, r1 = (r + 1 < rowCount) ? r + 1 : r;
					const float gx = (At(c1, r) - At(c0, r)) / (static_cast<float>(c1 - c0) * cellX);
					const float gz = (At(c, r1) - At(c, r0)) / (static_cast<float>(r1 - r0) * cellZ);
					const float slope01 = SmoothStep01((sqrtf(gx * gx + gz * gz) - 0.08f) / 0.12f);	// 勾配 8 % 以下は掘らない、20 % で全量
					const size_t i = static_cast<size_t>(r) * columns + c;
					tmp[i] = Params.FlowCarveDepth * powf(w[i], 0.7f) * slope01;
				}
			for (size_t i = 0; i < w.size(); ++i) OutHeights[i] -= tmp[i];
		}
		if (OutFlow) *OutFlow = w;
	}

	// v5: 熱侵食 (崖と河道の壁を安息角まで寝かせる)
	if (bThermal)
	{
		ThermalErodeHeightmap(OutHeights, columns, rowCount, fminf(cellX, cellZ), Params.ThermalIterations, Params.TalusAngle, Params.ThermalRate);
	}

	// 平坦化マスクを掛け直す (堆積 / 崩落 / 掘り込みが平地に残らないように)
	if (Params.FlatRadius > 0.0f && (bHydraulic || bThermal || bFlow))
	{
		for (unsigned int r = 0; r < rowCount; ++r)
		{
			const float z = CellZ(r);
			for (unsigned int c = 0; c < columns; ++c)
			{
				const float m = TerrainFlatMask(Params, noise, CellX(c), z);
				At(c, r) *= m;
				if (OutFlow) (*OutFlow)[static_cast<size_t>(r) * columns + c] *= m;
			}
		}
	}
}

FProceduralMeshSection FProceduralMeshBuilder::CreateTerrain(const FProceduralTerrainParams& Params,
	std::vector<float>* OutHeightmap, std::vector<float>* OutFlow)
{
	// 高さは格子で先に確定する (水食は点関数では表せない)。流量は砂の重みに使う
	std::vector<float> localHeights;
	std::vector<float> localFlow;
	std::vector<float>& heights = OutHeightmap ? *OutHeightmap : localHeights;
	std::vector<float>& flow = OutFlow ? *OutFlow : localFlow;
	const bool bWantFlow = OutFlow != nullptr || (Params.bLayerBlend && Params.FlowSandAmount > 0.0f);
	BuildTerrainHeightmap(Params, heights, bWantFlow ? &flow : nullptr);

	const unsigned int cols = (Params.SubdivisionsX < 1) ? 1 : Params.SubdivisionsX;
	const unsigned int rows = (Params.SubdivisionsZ < 1) ? 1 : Params.SubdivisionsZ;
	const unsigned int columns = cols + 1;

	// 位置のみ評価し、法線は後で面法線の平均から求める。
	// CreateParametricSurface は行 (v) ごとに列 (u) を回すので、格子の添字は u / v から戻せる
	FProceduralMeshSection section = CreateParametricSurface(
		[&](float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)
		{
			const float x = -Params.Width * 0.5f + u * Params.Width;
			const float z = Params.Depth * 0.5f - v * Params.Depth;
			const unsigned int c = static_cast<unsigned int>(u * static_cast<float>(cols) + 0.5f);
			const unsigned int r = static_cast<unsigned int>(v * static_cast<float>(rows) + 0.5f);
			const float h = heights[static_cast<size_t>(r) * columns + c];

			OutPosition = { x, h, z };
			OutNormal = { 0.0f, 1.0f, 0.0f };
		},
		cols, rows, Params.UVTiling);

	ComputeSmoothNormals(section);
	ComputeTangents(section);

	if (Params.bLayerBlend)
	{
		// ---- レイヤー重み -> 頂点カラー (r = 草, g = 岩, b = 砂)。平滑法線の傾斜と高さから ----
		// 岩が最優先 (急斜面は高さに関係なく岩)、残りを砂 / 草で分ける。しきい値は低周波 fBm で揺らす
		const FProceduralNoise layerNoise(Params.Seed ^ 0x5EEDu);
		const FProceduralNoise terrainNoise(Params.Seed);	// 平坦化マスクの不整形化と同じノイズ
		const float slopeJitterDeg = Params.LayerNoiseAmount * 10.0f;
		const float heightJitter = Params.LayerNoiseAmount * (Params.SandHeightEnd - Params.SandHeightStart);
		const float rockRange = fmaxf(Params.RockSlopeEnd - Params.RockSlopeStart, 1.0e-3f);
		const float sandRange = fmaxf(Params.SandHeightEnd - Params.SandHeightStart, 1.0e-3f);
		const bool bFlowSand = Params.FlowSandAmount > 0.0f && flow.size() == section.Vertices.size();
		for (size_t vi = 0; vi < section.Vertices.size(); ++vi)
		{
			VERTEX_3D& v = section.Vertices[vi];
			float jitter = 0.0f;
			if (Params.LayerNoiseFrequency > 0.0f && Params.LayerNoiseAmount > 0.0f)
			{
				jitter = layerNoise.FBM2D(v.Position.x * Params.LayerNoiseFrequency + 71.3f,
					v.Position.z * Params.LayerNoiseFrequency + 23.9f, 3, 2.0f, 0.5f);	// ~[-1, 1]
			}
			const float ny = (v.Normal.y < -1.0f) ? -1.0f : (v.Normal.y > 1.0f) ? 1.0f : v.Normal.y;
			const float slopeDeg = acosf(ny) * (180.0f / PM_PI) + jitter * slopeJitterDeg;
			const float wRock = SmoothStep01((slopeDeg - Params.RockSlopeStart) / rockRange);
			const float height = v.Position.y + jitter * heightJitter;
			// 平坦化した中央 (FlatRadius) は高さに関係なく砂 (ピクニックの地面)。遷移帯はマスクで混ざる
			const float flatSand = 1.0f - TerrainFlatMask(Params, terrainNoise, v.Position.x, v.Position.z);
			// v5: 沢 (流量の重み) にも砂を敷く
			const float flowSand = bFlowSand ? Saturate(flow[vi] * Params.FlowSandAmount * 2.0f) : 0.0f;
			const float wSand = fmaxf(fmaxf(1.0f - SmoothStep01((height - Params.SandHeightStart) / sandRange), flatSand), flowSand) * (1.0f - wRock);
			const float wGrass = fmaxf(1.0f - wRock - wSand, 0.0f);
			v.Color = { wGrass, wRock, wSand, 1.0f };
		}
	}
	else if (Params.bColorByHeight)
	{
		float minY = 1.0e30f;
		float maxY = -1.0e30f;
		for (const VERTEX_3D& v : section.Vertices)
		{
			minY = fminf(minY, v.Position.y);
			maxY = fmaxf(maxY, v.Position.y);
		}
		const float range = fmaxf(maxY - minY, 1.0e-6f);

		const XMVECTOR low = XMLoadFloat4(&Params.LowColor);
		const XMVECTOR high = XMLoadFloat4(&Params.HighColor);
		for (VERTEX_3D& v : section.Vertices)
		{
			const float t = (v.Position.y - minY) / range;
			XMStoreFloat4(&v.Color, XMVectorLerp(low, high, t));
		}
	}

	return section;
}

FProceduralMeshSection FProceduralMeshBuilder::CreateTerrainChunk(const FProceduralMeshSection& Grid,
	unsigned int Columns, unsigned int Rows,
	unsigned int Col0, unsigned int Col1, unsigned int Row0, unsigned int Row1,
	unsigned int Stride, float SkirtDepth)
{
	FProceduralMeshSection section;
	section.MaterialIndex = Grid.MaterialIndex;
	section.bAffectDistanceField = Grid.bAffectDistanceField;

	if (Columns < 2 || Rows < 2 || Grid.Vertices.size() < static_cast<size_t>(Columns) * Rows)
		return section;
	if (Col1 >= Columns) Col1 = Columns - 1;
	if (Row1 >= Rows) Row1 = Rows - 1;
	if (Col0 >= Col1 || Row0 >= Row1)
		return section;
	if (Stride < 1) Stride = 1;

	// ---- 間引いた列 / 行の添字 (端は必ず含める) ----
	auto MakeSteps = [Stride](unsigned int A, unsigned int B, std::vector<unsigned int>& Out)
		{
			Out.clear();
			for (unsigned int i = A; i < B; i += Stride) Out.push_back(i);
			Out.push_back(B);
		};
	std::vector<unsigned int> cols, rows;
	MakeSteps(Col0, Col1, cols);
	MakeSteps(Row0, Row1, rows);
	const unsigned int nc = static_cast<unsigned int>(cols.size());
	const unsigned int nr = static_cast<unsigned int>(rows.size());

	// ---- 面の頂点 (格子からコピー) ----
	section.Vertices.reserve(static_cast<size_t>(nc) * nr + (SkirtDepth > 0.0f ? 2u * (nc + nr) : 0u));
	section.Indices.reserve(static_cast<size_t>(nc - 1) * (nr - 1) * 6 + (SkirtDepth > 0.0f ? 2u * (nc + nr) * 6 : 0u));
	for (unsigned int r = 0; r < nr; ++r)
		for (unsigned int c = 0; c < nc; ++c)
			section.Vertices.push_back(Grid.Vertices[static_cast<size_t>(rows[r]) * Columns + cols[c]]);

	// 巻き順は CreateParametricSurface と同じく頂点法線を基準に決める
	for (unsigned int r = 0; r + 1 < nr; ++r)
	{
		for (unsigned int c = 0; c + 1 < nc; ++c)
		{
			const unsigned int i0 = r * nc + c;
			const unsigned int i1 = i0 + 1;
			const unsigned int i2 = i0 + nc;
			const unsigned int i3 = i2 + 1;
			AddTriangleOriented(section, i0, i1, i2);
			AddTriangleOriented(section, i1, i3, i2);
		}
	}

	if (!(SkirtDepth > 0.0f))
		return section;

	// ---- スカート: 外周の各辺の下に外向きの帯 ----
	// 辺の頂点列 (面の添字) と外向き方向 (ローカル XZ) を渡すと、下げた写しを足して帯を張る
	auto AddSkirt = [&](const std::vector<unsigned int>& EdgeIndices, const XMFLOAT3& Outward)
		{
			const unsigned int base = static_cast<unsigned int>(section.Vertices.size());
			for (unsigned int idx : EdgeIndices)
			{
				VERTEX_3D v = section.Vertices[idx];
				v.Position.y -= SkirtDepth;
				section.Vertices.push_back(v);
			}
			const XMVECTOR outward = XMLoadFloat3(&Outward);
			for (size_t i = 0; i + 1 < EdgeIndices.size(); ++i)
			{
				const unsigned int t0 = EdgeIndices[i];
				const unsigned int t1 = EdgeIndices[i + 1];
				const unsigned int b0 = base + static_cast<unsigned int>(i);
				const unsigned int b1 = b0 + 1;
				// 外向きに表が向くよう巻き順を決める (面の法線ではなく Outward を基準にする)
				auto AddFacing = [&](unsigned int I0, unsigned int I1, unsigned int I2)
					{
						const XMVECTOR n = GeometricNormal(section.Vertices[I0].Position, section.Vertices[I1].Position, section.Vertices[I2].Position);
						if (XMVectorGetX(XMVector3LengthSq(n)) < 1.0e-16f) return;
						if (XMVectorGetX(XMVector3Dot(n, outward)) >= 0.0f)
						{
							section.Indices.push_back(I0); section.Indices.push_back(I1); section.Indices.push_back(I2);
						}
						else
						{
							section.Indices.push_back(I0); section.Indices.push_back(I2); section.Indices.push_back(I1);
						}
					};
				AddFacing(t0, t1, b0);
				AddFacing(t1, b1, b0);
			}
		};

	std::vector<unsigned int> edge;
	// 行 0 = +Z 端 (CreateTerrain の格子: z = D/2 - v D)、最終行 = -Z 端、列 0 = -X 端、最終列 = +X 端
	edge.clear(); for (unsigned int c = 0; c < nc; ++c) edge.push_back(c);                     AddSkirt(edge, { 0.0f, 0.0f, 1.0f });
	edge.clear(); for (unsigned int c = 0; c < nc; ++c) edge.push_back((nr - 1) * nc + c);     AddSkirt(edge, { 0.0f, 0.0f, -1.0f });
	edge.clear(); for (unsigned int r = 0; r < nr; ++r) edge.push_back(r * nc);                AddSkirt(edge, { -1.0f, 0.0f, 0.0f });
	edge.clear(); for (unsigned int r = 0; r < nr; ++r) edge.push_back(r * nc + (nc - 1));     AddSkirt(edge, { 1.0f, 0.0f, 0.0f });

	return section;
}

FProceduralMeshSection FProceduralMeshBuilder::CreateRock(const FProceduralRockParams& Params)
{
	const FProceduralNoise noise(Params.Seed);

	FProceduralMeshSection section = CreateIcoSphere(1.0f, Params.Subdivisions);

	// 単位球の各頂点を法線方向に fBm で変位し、Stretch で非等方スケール
	for (VERTEX_3D& v : section.Vertices)
	{
		const XMFLOAT3 n = Normalize(v.Position);
		const float d = noise.FBM3D(n.x * Params.Frequency, n.y * Params.Frequency, n.z * Params.Frequency,
			Params.Octaves, Params.Lacunarity, Params.Persistence);
		const float r = Params.Radius * (1.0f + Params.Displacement * d);

		v.Position = { n.x * r * Params.Stretch.x, n.y * r * Params.Stretch.y, n.z * r * Params.Stretch.z };
	}

	if (Params.bFlatShading)
	{
		ComputeFlatNormals(section);
	}
	else
	{
		ComputeSmoothNormals(section);
	}
	ComputeTangents(section);

	return section;
}


// ============================================================
//  後処理
// ============================================================

void FProceduralMeshBuilder::ComputeSmoothNormals(FProceduralMeshSection& Section)
{
	std::vector<XMFLOAT3> accum(Section.Vertices.size(), XMFLOAT3{ 0.0f, 0.0f, 0.0f });

	for (size_t i = 0; i + 2 < Section.Indices.size(); i += 3)
	{
		const unsigned int i0 = Section.Indices[i];
		const unsigned int i1 = Section.Indices[i + 1];
		const unsigned int i2 = Section.Indices[i + 2];

		// 面積加重 (正規化しない外積)
		const XMFLOAT3 n = Store(GeometricNormal(
			Section.Vertices[i0].Position, Section.Vertices[i1].Position, Section.Vertices[i2].Position));

		for (unsigned int idx : { i0, i1, i2 })
		{
			accum[idx].x += n.x;
			accum[idx].y += n.y;
			accum[idx].z += n.z;
		}
	}

	for (size_t i = 0; i < Section.Vertices.size(); ++i)
	{
		Section.Vertices[i].Normal = Normalize(accum[i]);
	}
}

void FProceduralMeshBuilder::ComputeFlatNormals(FProceduralMeshSection& Section)
{
	std::vector<VERTEX_3D> vertices;
	std::vector<unsigned int> indices;
	vertices.reserve(Section.Indices.size());
	indices.reserve(Section.Indices.size());

	for (size_t i = 0; i + 2 < Section.Indices.size(); i += 3)
	{
		VERTEX_3D v0 = Section.Vertices[Section.Indices[i]];
		VERTEX_3D v1 = Section.Vertices[Section.Indices[i + 1]];
		VERTEX_3D v2 = Section.Vertices[Section.Indices[i + 2]];

		const XMFLOAT3 n = Normalize(Store(GeometricNormal(v0.Position, v1.Position, v2.Position)));
		v0.Normal = n;
		v1.Normal = n;
		v2.Normal = n;

		const unsigned int base = static_cast<unsigned int>(vertices.size());
		vertices.push_back(v0);
		vertices.push_back(v1);
		vertices.push_back(v2);
		indices.push_back(base);
		indices.push_back(base + 1);
		indices.push_back(base + 2);
	}

	Section.Vertices.swap(vertices);
	Section.Indices.swap(indices);
}

unsigned int FProceduralMeshBuilder::ComputeTangents(FProceduralMeshSection& Section)
{
	const size_t vertexCount = Section.Vertices.size();
	std::vector<XMFLOAT3> tan1(vertexCount, XMFLOAT3{ 0.0f, 0.0f, 0.0f });
	std::vector<XMFLOAT3> tan2(vertexCount, XMFLOAT3{ 0.0f, 0.0f, 0.0f });

	for (size_t i = 0; i + 2 < Section.Indices.size(); i += 3)
	{
		const unsigned int i0 = Section.Indices[i];
		const unsigned int i1 = Section.Indices[i + 1];
		const unsigned int i2 = Section.Indices[i + 2];

		const VERTEX_3D& v0 = Section.Vertices[i0];
		const VERTEX_3D& v1 = Section.Vertices[i1];
		const VERTEX_3D& v2 = Section.Vertices[i2];

		const XMFLOAT3 e1 = { v1.Position.x - v0.Position.x, v1.Position.y - v0.Position.y, v1.Position.z - v0.Position.z };
		const XMFLOAT3 e2 = { v2.Position.x - v0.Position.x, v2.Position.y - v0.Position.y, v2.Position.z - v0.Position.z };

		const float du1 = v1.TexCoord.x - v0.TexCoord.x;
		const float dv1 = v1.TexCoord.y - v0.TexCoord.y;
		const float du2 = v2.TexCoord.x - v0.TexCoord.x;
		const float dv2 = v2.TexCoord.y - v0.TexCoord.y;

		const float det = du1 * dv2 - du2 * dv1;
		if (fabsf(det) < 1.0e-12f)
		{
			continue;	// UV が縮退 (極など)
		}
		const float r = 1.0f / det;

		// sdir = dP/dU, tdir = dP/dV
		const XMFLOAT3 sdir = {
			(e1.x * dv2 - e2.x * dv1) * r,
			(e1.y * dv2 - e2.y * dv1) * r,
			(e1.z * dv2 - e2.z * dv1) * r };
		const XMFLOAT3 tdir = {
			(e2.x * du1 - e1.x * du2) * r,
			(e2.y * du1 - e1.y * du2) * r,
			(e2.z * du1 - e1.z * du2) * r };

		for (unsigned int idx : { i0, i1, i2 })
		{
			tan1[idx].x += sdir.x; tan1[idx].y += sdir.y; tan1[idx].z += sdir.z;
			tan2[idx].x += tdir.x; tan2[idx].y += tdir.y; tan2[idx].z += tdir.z;
		}
	}

	unsigned int negativeHandedness = 0;

	for (size_t i = 0; i < vertexCount; ++i)
	{
		VERTEX_3D& v = Section.Vertices[i];
		const XMVECTOR n = Load(v.Normal);
		const XMVECTOR t = Load(tan1[i]);

		// Gram-Schmidt で法線と直交化
		XMVECTOR tangent = XMVectorSubtract(t, XMVectorScale(n, XMVectorGetX(XMVector3Dot(n, t))));
		if (XMVectorGetX(XMVector3LengthSq(tangent)) < 1.0e-12f)
		{
			v.Tangent = FallbackTangent(v.Normal);
			continue;
		}
		tangent = XMVector3Normalize(tangent);
		v.Tangent = Store(tangent);

		// ハンドネス: cross(N, T) (シェーダが再構成する従法線) と dP/dV の向き
		if (XMVectorGetX(XMVector3Dot(XMVector3Cross(n, tangent), Load(tan2[i]))) < 0.0f)
		{
			++negativeHandedness;
		}
	}

	return negativeHandedness;
}

void FProceduralMeshBuilder::Transform(FProceduralMeshSection& Section, const XMMATRIX& Matrix)
{
	for (VERTEX_3D& v : Section.Vertices)
	{
		XMStoreFloat3(&v.Position, XMVector3TransformCoord(Load(v.Position), Matrix));
		v.Normal = Normalize(Store(XMVector3TransformNormal(Load(v.Normal), Matrix)));
		v.Tangent = Normalize(Store(XMVector3TransformNormal(Load(v.Tangent), Matrix)), { 1.0f, 0.0f, 0.0f });
	}
}

void FProceduralMeshBuilder::FlipWinding(FProceduralMeshSection& Section)
{
	for (size_t i = 0; i + 2 < Section.Indices.size(); i += 3)
	{
		std::swap(Section.Indices[i + 1], Section.Indices[i + 2]);
	}
}

void FProceduralMeshBuilder::SetVertexColor(FProceduralMeshSection& Section, const XMFLOAT4& Color)
{
	for (VERTEX_3D& v : Section.Vertices)
	{
		v.Color = Color;
	}
}

void FProceduralMeshBuilder::Append(FProceduralMeshSection& Destination, const FProceduralMeshSection& Source)
{
	const unsigned int offset = static_cast<unsigned int>(Destination.Vertices.size());

	Destination.Vertices.insert(Destination.Vertices.end(), Source.Vertices.begin(), Source.Vertices.end());
	Destination.Indices.reserve(Destination.Indices.size() + Source.Indices.size());
	for (unsigned int index : Source.Indices)
	{
		Destination.Indices.push_back(index + offset);
	}
}

unsigned int FProceduralMeshBuilder::CountInvertedTriangles(const FProceduralMeshSection& Section)
{
	unsigned int inverted = 0;

	for (size_t i = 0; i + 2 < Section.Indices.size(); i += 3)
	{
		const VERTEX_3D& v0 = Section.Vertices[Section.Indices[i]];
		const VERTEX_3D& v1 = Section.Vertices[Section.Indices[i + 1]];
		const VERTEX_3D& v2 = Section.Vertices[Section.Indices[i + 2]];

		const XMVECTOR geometric = GeometricNormal(v0.Position, v1.Position, v2.Position);
		if (XMVectorGetX(XMVector3LengthSq(geometric)) < 1.0e-16f)
		{
			continue;
		}

		const XMVECTOR reference = XMVectorAdd(XMVectorAdd(Load(v0.Normal), Load(v1.Normal)), Load(v2.Normal));
		if (XMVectorGetX(XMVector3Dot(geometric, reference)) < 0.0f)
		{
			++inverted;
		}
	}

	return inverted;
}

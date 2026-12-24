#include "libretroCrosshair.h"
#include "Supermodel.h"
#include "Graphics/New3D/New3D.h"
#include "Graphics/GLSLVersion.h"
#include "LibretroWrapper.h"
#include "OSD/libretro/gl_api.h"
#include <cstring>
#include <vector>
#include <fstream>
#include <algorithm>
#include <iterator>
#include "Inputs/Inputs.h"
#include "Util/Format.h"

// Reads the pixels of an uncompressed 32-bit BMP, the kind the crosshairs come in
static uint8_t* LoadBMPRaw(const std::string& filename, int& w, int& h) {
    std::ifstream f(filename, std::ios::in | std::ios::binary);
    unsigned char header[54];
    if (!f.read((char*)header, sizeof(header)) || header[0] != 'B' || header[1] != 'M')
        return nullptr;

    uint32_t offset, width, height;
    uint16_t bits;
    memcpy(&offset, &header[10], 4);
    memcpy(&width,  &header[18], 4);
    memcpy(&height, &header[22], 4);
    memcpy(&bits,   &header[28], 2);
    if (bits != 32 || width == 0 || height == 0 || width > 4096 || height > 4096)
        return nullptr;

    const size_t size = (size_t)4 * width * height;
    uint8_t* data = new uint8_t[size];
    f.seekg(offset);
    if (!f.read((char*)data, size)) {
        delete[] data;
        return nullptr;
    }

    w = (int)width;
    h = (int)height;
    return data;
}

Result CCrosshair::Init()
{
  const std::string p1CrosshairFile = Util::Format() << LibretroWrapper::GetAssetsPath() << "p1crosshair.bmp";
  const std::string p2CrosshairFile = Util::Format() << LibretroWrapper::GetAssetsPath() << "p2crosshair.bmp";

  m_crosshairStyle = Util::ToLower(m_config["CrosshairStyle"].ValueAs<std::string>());
  if (m_crosshairStyle == "bmp")
    m_isBitmapCrosshair = true;
  else if (m_crosshairStyle == "vector")
    m_isBitmapCrosshair = false;
  else
  {
    ErrorLog("Invalid crosshair style '%s', must be 'vector' or 'bmp'. Reverting to 'vector'.\n", m_crosshairStyle.c_str());
    m_isBitmapCrosshair = false;
  }

  // For now, let's use the bitmap metadata
  int w1, h1, w2, h2;
  uint8_t* pixelsP1 = m_isBitmapCrosshair ? LoadBMPRaw(p1CrosshairFile, w1, h1) : nullptr;
  uint8_t* pixelsP2 = m_isBitmapCrosshair ? LoadBMPRaw(p2CrosshairFile, w2, h2) : nullptr;

  if (!pixelsP1 || !pixelsP2) {
      // If files missing, fallback to vector style
      m_isBitmapCrosshair = false;
  } else {
      m_p1CrosshairW = w1; m_p1CrosshairH = h1;
      m_p2CrosshairW = w2; m_p2CrosshairH = h2;

      if (g_rhi) {
        uint8_t* const pixels[2] = { pixelsP1, pixelsP2 };
        const int texels[2] = { w1 * h1, w2 * h2 };

        for (int i = 0; i < 2; i++) {
          for (int j = 0; j < texels[i]; j++)
            std::swap(pixels[i][j * 4], pixels[i][j * 4 + 2]);	// BGRA to RGBA
        }
        g_rhi->ui_texture(RHI_UI_CROSSHAIR1, w1, h1, (const uint32_t*)pixelsP1);
        g_rhi->ui_texture(RHI_UI_CROSSHAIR2, w2, h2, (const uint32_t*)pixelsP2);
      }
      else {
        glGenTextures(2, m_crosshairTexId);

        glBindTexture(GL_TEXTURE_2D, m_crosshairTexId[0]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, m_p1CrosshairW, m_p1CrosshairH, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixelsP1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

        glBindTexture(GL_TEXTURE_2D, m_crosshairTexId[1]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, m_p2CrosshairW, m_p2CrosshairH, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixelsP2);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

        glBindTexture(GL_TEXTURE_2D, 0);
      }
  }
  delete[] pixelsP1;
  delete[] pixelsP2;

  // FIXED: Libretro handles scaling via the frontend. 
  // We set DPI multiplier to 1.0 (neutral).
  m_diagDpi = 96.0f; m_hDpi = 96.0f; m_vDpi = 96.0f;
  m_dpiMultiplicator = 1.0f; 

  // ... Vertex coordinates logic remains the same ...
  m_uvCoord.emplace_back(0.0f, 0.0f);
  m_uvCoord.emplace_back(1.0f, 0.0f);
  m_uvCoord.emplace_back(1.0f, 1.0f);
  m_uvCoord.emplace_back(0.0f, 0.0f);
  m_uvCoord.emplace_back(1.0f, 1.0f);
  m_uvCoord.emplace_back(0.0f, 1.0f);

  BuildCrosshairVertices();

  if (g_rhi)
    return Result::OKAY;

  std::string versionStr = Graphics::GLSLVersion::Get3D();

  std::string vShader = versionStr + R"glsl(
    uniform mat4 mvp;
    layout(location = 0) in vec3 inVertices;
    layout(location = 1) in vec2 vertexUV;
    out vec2 UV;
    void main(void) {
      gl_Position = mvp * vec4(inVertices,1.0);
      UV = vertexUV;
    }
  )glsl";

  std::string fShader = versionStr + R"glsl(
    uniform vec4 colour;
    uniform sampler2D CrosshairTexture;
    uniform bool isBitmap;
    out vec4 fragColour;
    in vec2 UV;
    void main(void) {
      if (!isBitmap) fragColour = colour;
      else fragColour = colour * texture(CrosshairTexture, UV);
    }
  )glsl";

  m_shader.LoadShaders(vShader.c_str(), fShader.c_str());
  m_shader.GetUniformLocationMap("mvp");
  m_shader.GetUniformLocationMap("CrosshairTexture");
  m_shader.GetUniformLocationMap("colour");
  m_shader.GetUniformLocationMap("isBitmap");

  m_vbo.Create(GL_ARRAY_BUFFER, GL_DYNAMIC_DRAW, sizeof(BasicVertex) * (MaxVerts));
  m_textvbo.Create(GL_ARRAY_BUFFER, GL_DYNAMIC_DRAW, sizeof(UVCoords) * m_uvCoord.size());

  glGenVertexArrays(1, &m_vao);
  glBindVertexArray(m_vao);

  m_vbo.Bind(true);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BasicVertex), 0);
  glEnableVertexAttribArray(0);

  m_textvbo.Bind(true);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(UVCoords), 0);
  glEnableVertexAttribArray(1);

  glBindVertexArray(0);

  return Result::OKAY;
}

// ... BuildCrosshairVertices, DrawCrosshair, Update, and GunToViewCoords remain unchanged ...
// They use pure OpenGL and Supermodel math logic.

void CCrosshair::BuildCrosshairVertices()
{
  m_verts.clear();
  if (!m_isBitmapCrosshair)
  {
    m_verts.emplace_back(0.0f, m_dist);
    m_verts.emplace_back(m_base / 2.0f, (m_dist + m_height));
    m_verts.emplace_back(-m_base / 2.0f, (m_dist + m_height));
    m_verts.emplace_back(0.0f, -m_dist);
    m_verts.emplace_back(-m_base / 2.0f, -(m_dist + m_height));
    m_verts.emplace_back(m_base / 2.0f, -(m_dist + m_height));
    m_verts.emplace_back(-m_dist, 0.0f);
    m_verts.emplace_back(-m_dist - m_height, (m_base / 2.0f));
    m_verts.emplace_back(-m_dist - m_height, -(m_base / 2.0f));
    m_verts.emplace_back(m_dist, 0.0f);
    m_verts.emplace_back(m_dist + m_height, -(m_base / 2.0f));
    m_verts.emplace_back(m_dist + m_height, (m_base / 2.0f));
  }
  else
  {
    m_verts.emplace_back(-m_squareSize / 2.0f, -m_squareSize / 2.0f);
    m_verts.emplace_back(m_squareSize / 2.0f, -m_squareSize / 2.0f);
    m_verts.emplace_back(m_squareSize / 2.0f, m_squareSize / 2.0f);
    m_verts.emplace_back(-m_squareSize / 2.0f, -m_squareSize / 2.0f);
    m_verts.emplace_back(m_squareSize / 2.0f, m_squareSize / 2.0f);
    m_verts.emplace_back(-m_squareSize / 2.0f, m_squareSize / 2.0f);
  }
}

// ... Rest of the file is purely OpenGL logic which is fine ...

void CCrosshair::DrawCrosshairRhi(float x, float y, int player, const rhi_rect_t& viewport)
{
  const float aspect = (float)viewport.width / (float)viewport.height;
  const float scale = m_isBitmapCrosshair ? m_dpiMultiplicator * m_scaleBitmap : m_dpiMultiplicator;
  rhi_ui_vertex_t v[12];
  rhi_ui_t ui;

  ui.vertex_count = (unsigned)std::min(m_verts.size(), std::size(v));
  for (unsigned i = 0; i < ui.vertex_count; i++) {
    v[i].x = m_verts[i].x;
    v[i].y = m_verts[i].y;
    v[i].u = m_isBitmapCrosshair ? m_uvCoord[i].x : 0.0f;
    v[i].v = m_isBitmapCrosshair ? m_uvCoord[i].y : 0.0f;
    v[i].colour[0] = (m_isBitmapCrosshair || player == 0) ? 255 : 0;
    v[i].colour[1] = (m_isBitmapCrosshair || player != 0) ? 255 : 0;
    v[i].colour[2] = m_isBitmapCrosshair ? 255 : 0;
    v[i].colour[3] = 255;
  }
  ui.vertices = v;
  ui.indices = nullptr;
  ui.index_count = 0;
  ui.scale[0] = scale;
  ui.scale[1] = scale * aspect;
  ui.offset[0] = x;
  ui.offset[1] = y;
  ui.viewport = ui.scissor = viewport;
  ui.texture = !m_isBitmapCrosshair ? RHI_UI_WHITE : player == 0 ? RHI_UI_CROSSHAIR1 : RHI_UI_CROSSHAIR2;
  ui.blend = m_isBitmapCrosshair;
  g_rhi->ui_draw(&ui);
}

void CCrosshair::DrawCrosshair(New3D::Mat4 matrix, float x, float y, int player, unsigned int xRes, unsigned int yRes)
{
  float aspect = (float)xRes / (float)yRes;
  float r=0.0f, g=0.0f, b=0.0f;
  int count = (int)m_verts.size();
  if (count > MaxVerts) count = MaxVerts;

  m_shader.EnableShader();
  matrix.Translate(x, y, 0);

  if (!m_isBitmapCrosshair)
  {
    if (player == 0) r = 1.0f; else g = 1.0f;
    matrix.Scale(m_dpiMultiplicator, m_dpiMultiplicator * aspect, 1.0f);
    glUniformMatrix4fv(m_shader.uniformLocMap["mvp"], 1, GL_FALSE, matrix);
    glUniform4f(m_shader.uniformLocMap["colour"], r, g, b, 1.0f);
    glUniform1i(m_shader.uniformLocMap["isBitmap"], false);
    m_vbo.Bind(true);
    m_vbo.BufferSubData(0, count * sizeof(BasicVertex), m_verts.data());
  }
  else
  {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_crosshairTexId[player]);
    matrix.Scale(m_dpiMultiplicator * m_scaleBitmap, m_dpiMultiplicator * m_scaleBitmap * aspect, 1.0f);
    glUniformMatrix4fv(m_shader.uniformLocMap["mvp"], 1, GL_FALSE, matrix);
    glUniform1i(m_shader.uniformLocMap["CrosshairTexture"], 0);
    glUniform4f(m_shader.uniformLocMap["colour"], 1.0f, 1.0f, 1.0f, 1.0f);
    glUniform1i(m_shader.uniformLocMap["isBitmap"], true);
    m_vbo.Bind(true);
    m_vbo.BufferSubData(0, count * sizeof(BasicVertex), m_verts.data());
    m_textvbo.Bind(true);
    m_textvbo.BufferSubData(0, m_uvCoord.size() * sizeof(UVCoords), m_uvCoord.data());
  }

  glBindVertexArray(m_vao);
  glDrawArrays(GL_TRIANGLES, 0, count);
  glBindVertexArray(0);
  m_shader.DisableShader();
}

void CCrosshair::Update(uint32_t currentInputs, CInputs* Inputs, unsigned int xOffset, unsigned int yOffset, unsigned int xRes, unsigned int yRes, unsigned int totalYRes)
{
  bool offscreenTrigger[2]{false};
  float x[2]{ 0.0f }, y[2]{ 0.0f };

  // Use the safe iterator logic we established for config to prevent range_error
  unsigned crosshairs = 3; // Default both on
  for (auto it = m_config.begin(); it != m_config.end(); ++it) {
      if (it->Key() == "Crosshairs") {
          crosshairs = it->ValueAs<unsigned>() & 3;
          break;
      }
  }

  if (!crosshairs) return;

  if (!g_rhi) {
    glViewport(xOffset, yOffset, xRes, yRes);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);

    if (m_isBitmapCrosshair) {
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
      glDisable(GL_BLEND);
    }
  }

  New3D::Mat4 m;
  m.Ortho(0.0, 1.0, 1.0, 0.0, -1.0f, 1.0f);

  // Logic for GunToViewCoords remains exactly as is
  if (currentInputs & Game::INPUT_ANALOG_GUN1) {
    x[0] = ((float)Inputs->analogGunX[0]->value / 255.0f);
    y[0] = ((255.0f - (float)Inputs->analogGunY[0]->value) / 255.0f);
    offscreenTrigger[0] = Inputs->analogTriggerLeft[0]->value || Inputs->analogTriggerRight[0]->value;
  } else if (currentInputs & Game::INPUT_GUN1) {
    x[0] = (float)Inputs->gunX[0]->value; y[0] = (float)Inputs->gunY[0]->value;
    GunToViewCoords(&x[0], &y[0]);
    offscreenTrigger[0] = (Inputs->trigger[0]->offscreenValue) > 0;
  }
  
  if (currentInputs & Game::INPUT_ANALOG_GUN2) {
    x[1] = ((float)Inputs->analogGunX[1]->value / 255.0f);
    y[1] = ((255.0f - (float)Inputs->analogGunY[1]->value) / 255.0f);
    offscreenTrigger[1] = Inputs->analogTriggerLeft[1]->value || Inputs->analogTriggerRight[1]->value;
  } else if (currentInputs & Game::INPUT_GUN2) {
    x[1] = (float)Inputs->gunX[1]->value; y[1] = (float)Inputs->gunY[1]->value;
    GunToViewCoords(&x[1], &y[1]);
    offscreenTrigger[1] = (Inputs->trigger[1]->offscreenValue) > 0;
  }

  if (g_rhi) {
    const rhi_rect_t viewport = { (int)xOffset, (int)(totalYRes - yOffset - yRes), (int)xRes, (int)yRes };

    for (int i = 0; i < 2; i++) {
      if ((crosshairs & (1 << i)) && !offscreenTrigger[i])
        DrawCrosshairRhi(x[i], y[i], i, viewport);
    }
    return;
  }

  if ((crosshairs & 1) && !offscreenTrigger[0]) DrawCrosshair(m, x[0], y[0], 0, xRes, yRes);
  if ((crosshairs & 2) && !offscreenTrigger[1]) DrawCrosshair(m, x[1], y[1], 1, xRes, yRes);
}

void CCrosshair::GunToViewCoords(float* x, float* y)
{
  *x = (*x - 150.0f) / (651.0f - 150.0f);
  *y = (*y - 80.0f) / (465.0f - 80.0f);
}

CCrosshair::CCrosshair(const Util::Config::Node& config)
  : m_config(config) {}

CCrosshair::~CCrosshair() {}
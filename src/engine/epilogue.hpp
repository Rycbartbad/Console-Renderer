} // namespace render_engine

// Define RENDER_ENGINE_NO_GLOBAL_ALIASES before inclusion for a clean namespace.
#ifndef RENDER_ENGINE_NO_GLOBAL_ALIASES
namespace platform = render_engine::platform;
using render_engine::Vec2;
using render_engine::Vec2f;
using render_engine::Vec3;
using render_engine::Vec4;
using render_engine::Color;
using render_engine::Mat4;
using render_engine::Texture;
using render_engine::PBRTables;
using render_engine::EnvironmentIBL;
using render_engine::Material;
using render_engine::Mesh;
using render_engine::Light;
using render_engine::FogConfig;
using render_engine::ShadowMap;
using render_engine::RenderEffects;
using render_engine::Tile;
using render_engine::ID;
using render_engine::AA;
using render_engine::TerminalProtocol;
using render_engine::DebugView;
using render_engine::Cell;
using render_engine::Stopwatch;
using render_engine::Key;
using render_engine::EventType;
using render_engine::Event;
using render_engine::InputState;
using render_engine::Screen;
using render_engine::TileScreen;
using render_engine::ScreenBounds;
using render_engine::Camera;
using render_engine::LightPrecomp;
using render_engine::ScreenTriangle;
using render_engine::TriBatch;
using render_engine::ScreenTriangleSoA;
using render_engine::Line;
using render_engine::Triangle;
using render_engine::Transform;
using render_engine::Layer2D;
using render_engine::Widget;
using render_engine::Label;
using render_engine::Button;
using render_engine::TUI;
using render_engine::Renderer;
using render_engine::partition_tiles;
using render_engine::pack_color;
using render_engine::unpack_color;
using render_engine::pi;
using render_engine::clamp;
using render_engine::lerp;
using enum render_engine::AA;
#endif

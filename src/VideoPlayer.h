#pragma once

// Plays one video file with the Media Foundation Media Engine in frame-server
// mode and exposes its current frame as a shader resource on the game's D3D11
// device.
//
// Decoding runs on a private D3D11 device created on the game's adapter, so
// the game device is never switched to multithread-protected mode. Frames
// reach the game device through a keyed-mutex shared texture; when the driver
// (or a translation layer) refuses that, each frame is copied through the CPU
// instead. Audio is rendered by the Media Engine itself.
//
// Every method must be called from the game's main thread.
class VideoPlayer
{
public:
	VideoPlayer() = default;
	~VideoPlayer();

	VideoPlayer(const VideoPlayer&) = delete;
	VideoPlayer& operator=(const VideoPlayer&) = delete;

	bool Open(const std::filesystem::path& a_file, ID3D11Device* a_gameDevice, ID3D11DeviceContext* a_gameContext, float a_volume);
	void Close();

	// Pulls the newest decoded frame, if any, and acquires the shared texture
	// for the game device. Call once per rendered frame before drawing.
	void BeginFrame();
	// Releases the shared texture after the draw calls that sample it.
	void EndFrame();

	void SetVolume(float a_volume);

	[[nodiscard]] bool                      IsOpen() const noexcept { return _engine != nullptr; }
	[[nodiscard]] bool                      HasFrame() const noexcept { return _hasFrame && _frameUsable; }
	[[nodiscard]] ID3D11ShaderResourceView* GetFrame() const noexcept { return _gameSRV.Get(); }
	[[nodiscard]] std::uint32_t             Width() const noexcept { return _width; }
	[[nodiscard]] std::uint32_t             Height() const noexcept { return _height; }
	[[nodiscard]] bool                      HasEnded() const;
	[[nodiscard]] bool                      HasFailed() const;
	[[nodiscard]] double                    Position() const;
	[[nodiscard]] double                    Duration() const;

private:
	class Notify;

	enum class Turn
	{
		kDecoder,  // shared texture key 0: the decoder device may write
		kGame,     // shared texture key 1: the game device may read
	};

	bool CreateDecoderDevice(ID3D11Device* a_gameDevice);
	void CreateTargets(std::uint32_t a_width, std::uint32_t a_height);
	bool CreateSharedTargets(bool a_onGameDevice);
	bool CreateCopyTargets();
	void ReleaseTargets();
	void CopyThroughCPU();

	// Media Engine
	ComPtr<IMFMediaEngine>       _engine;
	ComPtr<IMFDXGIDeviceManager> _dxgiManager;
	Notify*                      _notify{ nullptr };
	BSTR                         _url{ nullptr };
	bool                         _mfStarted{ false };
	bool                         _comInitialized{ false };

	// Decoder side (private device)
	ComPtr<ID3D11Device>        _decDevice;
	ComPtr<ID3D11DeviceContext> _decContext;
	ComPtr<ID3D11Texture2D>     _decTexture;
	ComPtr<IDXGIKeyedMutex>     _decMutex;
	ComPtr<ID3D11Texture2D>     _decStaging;

	// Game side
	ID3D11Device*                    _gameDevice{ nullptr };
	ID3D11DeviceContext*             _gameContext{ nullptr };
	ComPtr<ID3D11Texture2D>          _gameTexture;
	ComPtr<IDXGIKeyedMutex>          _gameMutex;
	ComPtr<ID3D11ShaderResourceView> _gameSRV;

	std::uint32_t _width{ 0 };
	std::uint32_t _height{ 0 };
	Turn          _turn{ Turn::kDecoder };
	bool          _shared{ false };
	bool          _targetsFailed{ false };
	bool          _hasFrame{ false };
	bool          _frameUsable{ false };  // the game device may sample the frame this tick
};

#include "VideoPlayer.h"

namespace
{
	std::string HrText(HRESULT a_hr)
	{
		return std::format("0x{:08X}", static_cast<std::uint32_t>(a_hr));
	}

	// Keyed-mutex waits are short: both sides run one after the other on the
	// same thread, so a key that is not available at once will not become
	// available by waiting longer, and a long timeout would freeze a frame.
	constexpr DWORD kKeyTimeoutMs = 8;
}

// Receives Media Engine events. Called on Media Foundation worker threads, so
// it only flips atomics that the main thread reads.
class VideoPlayer::Notify final : public IMFMediaEngineNotify
{
public:
	std::atomic_bool ended{ false };
	std::atomic_bool failed{ false };

	STDMETHODIMP QueryInterface(REFIID a_riid, void** a_out) override
	{
		if (!a_out) {
			return E_POINTER;
		}
		if (a_riid == __uuidof(IUnknown) || a_riid == __uuidof(IMFMediaEngineNotify)) {
			*a_out = static_cast<IMFMediaEngineNotify*>(this);
			AddRef();
			return S_OK;
		}
		*a_out = nullptr;
		return E_NOINTERFACE;
	}

	STDMETHODIMP_(ULONG) AddRef() override { return ++_refs; }

	STDMETHODIMP_(ULONG) Release() override
	{
		const auto refs = --_refs;
		if (refs == 0) {
			delete this;
		}
		return refs;
	}

	STDMETHODIMP EventNotify(DWORD a_event, DWORD_PTR a_param1, DWORD a_param2) override
	{
		switch (a_event) {
		case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
			logger::info("Video metadata loaded");
			break;
		case MF_MEDIA_ENGINE_EVENT_ENDED:
			ended = true;
			break;
		case MF_MEDIA_ENGINE_EVENT_ERROR:
			logger::error("Media Engine error: code {} hr {}", static_cast<std::uint64_t>(a_param1), HrText(static_cast<HRESULT>(a_param2)));
			failed = true;
			break;
		default:
			break;
		}
		return S_OK;
	}

private:
	std::atomic<ULONG> _refs{ 1 };
};

VideoPlayer::~VideoPlayer()
{
	Close();
}

bool VideoPlayer::Open(const std::filesystem::path& a_file, ID3D11Device* a_gameDevice, ID3D11DeviceContext* a_gameContext, float a_volume)
{
	Close();

	if (!a_gameDevice || !a_gameContext) {
		logger::error("Game D3D11 device not available");
		return false;
	}
	_gameDevice = a_gameDevice;
	_gameContext = a_gameContext;

	// S_OK and S_FALSE both need a matching CoUninitialize. RPC_E_CHANGED_MODE
	// means the thread is already single-threaded: Media Foundation objects are
	// free-threaded and work from there too, and nothing is to be undone.
	const auto coHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	_comInitialized = SUCCEEDED(coHr);

	auto hr = ::MFStartup(MF_VERSION);
	if (FAILED(hr)) {
		logger::error("MFStartup failed: {}", HrText(hr));
		Close();
		return false;
	}
	_mfStarted = true;

	if (!CreateDecoderDevice(a_gameDevice)) {
		Close();
		return false;
	}

	UINT resetToken = 0;
	hr = ::MFCreateDXGIDeviceManager(&resetToken, &_dxgiManager);
	if (SUCCEEDED(hr)) {
		hr = _dxgiManager->ResetDevice(_decDevice.Get(), resetToken);
	}
	if (FAILED(hr)) {
		logger::error("DXGI device manager setup failed: {}", HrText(hr));
		Close();
		return false;
	}

	ComPtr<IMFAttributes> attributes;
	hr = ::MFCreateAttributes(&attributes, 3);
	if (FAILED(hr)) {
		logger::error("MFCreateAttributes failed: {}", HrText(hr));
		Close();
		return false;
	}

	_notify = new Notify();
	attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, _notify);
	attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, _dxgiManager.Get());
	attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);

	ComPtr<IMFMediaEngineClassFactory> factory;
	hr = ::CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
	if (FAILED(hr)) {
		logger::error("Media Engine class factory unavailable: {}", HrText(hr));
		Close();
		return false;
	}

	// No playback window and no visual: frame-server mode, frames are pulled
	// with OnVideoStreamTick / TransferVideoFrame.
	hr = factory->CreateInstance(0, attributes.Get(), &_engine);
	if (FAILED(hr)) {
		logger::error("Media Engine creation failed: {}", HrText(hr));
		Close();
		return false;
	}

	// Kept alive until Close: the engine loads the source asynchronously.
	_url = ::SysAllocString(a_file.wstring().c_str());
	hr = _engine->SetSource(_url);
	if (FAILED(hr)) {
		logger::error("SetSource failed for {}: {}", a_file.string(), HrText(hr));
		Close();
		return false;
	}

	SetVolume(a_volume);
	hr = _engine->Play();
	if (FAILED(hr)) {
		logger::error("Play failed: {}", HrText(hr));
		Close();
		return false;
	}

	logger::info("Playing {}", a_file.string());
	return true;
}

void VideoPlayer::Close()
{
	if (_engine) {
		_engine->Shutdown();
		_engine.Reset();
	}

	ReleaseTargets();
	_dxgiManager.Reset();
	_decContext.Reset();
	_decDevice.Reset();

	if (_notify) {
		_notify->Release();
		_notify = nullptr;
	}
	if (_url) {
		::SysFreeString(_url);
		_url = nullptr;
	}
	if (_mfStarted) {
		::MFShutdown();
		_mfStarted = false;
	}
	if (_comInitialized) {
		::CoUninitialize();
		_comInitialized = false;
	}

	_gameDevice = nullptr;
	_gameContext = nullptr;
	_width = 0;
	_height = 0;
	_targetsFailed = false;
}

bool VideoPlayer::CreateDecoderDevice(ID3D11Device* a_gameDevice)
{
	// Same adapter as the game, or the shared texture cannot be opened.
	ComPtr<IDXGIDevice>  dxgiDevice;
	ComPtr<IDXGIAdapter> adapter;
	if (SUCCEEDED(a_gameDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
		dxgiDevice->GetAdapter(&adapter);
	}

	constexpr D3D_FEATURE_LEVEL levels[] = {
		D3D_FEATURE_LEVEL_11_1,
		D3D_FEATURE_LEVEL_11_0,
		D3D_FEATURE_LEVEL_10_1,
		D3D_FEATURE_LEVEL_10_0,
	};

	// Video support enables hardware decoding. Without it the Media Engine can
	// still fall back to software decoding on some systems.
	constexpr UINT flagSets[] = {
		D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		D3D11_CREATE_DEVICE_BGRA_SUPPORT,
	};

	HRESULT hr = E_FAIL;
	for (const auto flags : flagSets) {
		hr = ::D3D11CreateDevice(
			adapter.Get(),
			adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
			nullptr,
			flags,
			levels,
			static_cast<UINT>(std::size(levels)),
			D3D11_SDK_VERSION,
			&_decDevice,
			nullptr,
			&_decContext);
		if (SUCCEEDED(hr)) {
			logger::info("Decoder device created (video support: {})", (flags & D3D11_CREATE_DEVICE_VIDEO_SUPPORT) != 0);
			break;
		}
	}
	if (FAILED(hr)) {
		logger::error("Decoder device creation failed: {}", HrText(hr));
		return false;
	}

	{
		DXGI_ADAPTER_DESC adapterDesc{};
		std::string       adapterName = "default";
		if (adapter && SUCCEEDED(adapter->GetDesc(&adapterDesc))) {
			adapterName = SKSE::stl::utf16_to_utf8(adapterDesc.Description).value_or("?");
		}
		logger::info("Adapter '{}', feature level game 0x{:X} decoder 0x{:X}{}",
			adapterName,
			static_cast<int>(a_gameDevice->GetFeatureLevel()),
			static_cast<int>(_decDevice->GetFeatureLevel()),
			_decDevice.Get() == a_gameDevice ? ", decoder device IS the game device (D3D11CreateDevice is hooked)" : "");
	}

	// The Media Engine uses this device from its own threads.
	ComPtr<ID3D10Multithread> multithread;
	if (SUCCEEDED(_decDevice.As(&multithread))) {
		multithread->SetMultithreadProtected(TRUE);
	}
	return true;
}

void VideoPlayer::CreateTargets(std::uint32_t a_width, std::uint32_t a_height)
{
	_width = a_width;
	_height = a_height;

	// Owned by the decoder device first, then by the game device: some
	// drivers or in-process hooks refuse one direction and not the other.
	for (const bool onGameDevice : { false, true }) {
		if (CreateSharedTargets(onGameDevice)) {
			_shared = true;
			_turn = Turn::kDecoder;
			logger::info("Video {}x{}, shared texture path (created on the {} device)", _width, _height, onGameDevice ? "game" : "decoder");
			return;
		}
		ReleaseTargets();
	}

	if (CreateCopyTargets()) {
		_shared = false;
		logger::info("Video {}x{}, CPU copy path", _width, _height);
		return;
	}
	ReleaseTargets();

	logger::error("Could not create video textures for {}x{}", a_width, a_height);
	_targetsFailed = true;
}

bool VideoPlayer::CreateSharedTargets(bool a_onGameDevice)
{
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = _width;
	desc.Height = _height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

	auto* owner = a_onGameDevice ? _gameDevice : _decDevice.Get();
	auto* other = a_onGameDevice ? _decDevice.Get() : _gameDevice;
	auto& ownerTexture = a_onGameDevice ? _gameTexture : _decTexture;
	auto& otherTexture = a_onGameDevice ? _decTexture : _gameTexture;
	const auto side = a_onGameDevice ? "game"sv : "decoder"sv;

	auto hr = owner->CreateTexture2D(&desc, nullptr, &ownerTexture);
	if (FAILED(hr)) {
		logger::warn("Shared texture creation on the {} device failed: {} ({}x{} fmt {} bind 0x{:X} misc 0x{:X})",
			side, HrText(hr), desc.Width, desc.Height, static_cast<int>(desc.Format), desc.BindFlags, desc.MiscFlags);
		return false;
	}

	ComPtr<IDXGIResource> resource;
	HANDLE                handle = nullptr;
	if (FAILED(hr = ownerTexture.As(&resource)) || FAILED(hr = resource->GetSharedHandle(&handle)) || !handle) {
		logger::warn("Shared handle unavailable ({} device): {}", side, HrText(hr));
		return false;
	}
	if (FAILED(hr = other->OpenSharedResource(handle, IID_PPV_ARGS(&otherTexture)))) {
		logger::warn("Opening the shared texture failed ({} device owner): {}", side, HrText(hr));
		return false;
	}
	if (FAILED(hr = _decTexture.As(&_decMutex)) || FAILED(hr = _gameTexture.As(&_gameMutex))) {
		logger::warn("Shared texture has no keyed mutex ({} device owner): {}", side, HrText(hr));
		return false;
	}
	if (FAILED(hr = _gameDevice->CreateShaderResourceView(_gameTexture.Get(), nullptr, &_gameSRV))) {
		logger::warn("Shader resource view creation failed: {}", HrText(hr));
		return false;
	}
	return true;
}

bool VideoPlayer::CreateCopyTargets()
{
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = _width;
	desc.Height = _height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;

	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	auto hr = _decDevice->CreateTexture2D(&desc, nullptr, &_decTexture);
	if (FAILED(hr)) {
		logger::warn("Decoder texture creation failed: {} ({}x{})", HrText(hr), desc.Width, desc.Height);
		return false;
	}

	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(hr = _decDevice->CreateTexture2D(&desc, nullptr, &_decStaging))) {
		logger::warn("Staging texture creation failed: {}", HrText(hr));
		return false;
	}

	desc.Usage = D3D11_USAGE_DYNAMIC;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	if (FAILED(hr = _gameDevice->CreateTexture2D(&desc, nullptr, &_gameTexture))) {
		logger::warn("Dynamic texture creation failed: {}", HrText(hr));
		return false;
	}
	if (FAILED(hr = _gameDevice->CreateShaderResourceView(_gameTexture.Get(), nullptr, &_gameSRV))) {
		logger::warn("Shader resource view creation failed: {}", HrText(hr));
		return false;
	}
	return true;
}

void VideoPlayer::ReleaseTargets()
{
	_gameSRV.Reset();
	_gameMutex.Reset();
	_gameTexture.Reset();
	_decStaging.Reset();
	_decMutex.Reset();
	_decTexture.Reset();
	_shared = false;
	_hasFrame = false;
	_frameUsable = false;
	_turn = Turn::kDecoder;
}

void VideoPlayer::BeginFrame()
{
	_frameUsable = false;
	if (!_engine) {
		return;
	}

	if (!_decTexture && !_targetsFailed) {
		DWORD width = 0;
		DWORD height = 0;
		if (SUCCEEDED(_engine->GetNativeVideoSize(&width, &height)) && width > 0 && height > 0) {
			CreateTargets(width, height);
		}
	}
	if (!_decTexture) {
		return;
	}

	LONGLONG   pts = 0;
	const bool newFrame = _engine->OnVideoStreamTick(&pts) == S_OK;
	const RECT target{ 0, 0, static_cast<LONG>(_width), static_cast<LONG>(_height) };
	const MFARGB border{ 0, 0, 0, 255 };

	if (!_shared) {
		if (newFrame && SUCCEEDED(_engine->TransferVideoFrame(_decTexture.Get(), nullptr, &target, &border))) {
			CopyThroughCPU();
		}
		_frameUsable = _hasFrame;
		return;
	}

	if (_turn == Turn::kDecoder && _decMutex->AcquireSync(0, kKeyTimeoutMs) == S_OK) {
		if (newFrame && SUCCEEDED(_engine->TransferVideoFrame(_decTexture.Get(), nullptr, &target, &border))) {
			_hasFrame = true;
		}
		_decMutex->ReleaseSync(1);
		_turn = Turn::kGame;
	}
	if (_turn == Turn::kGame && _gameMutex->AcquireSync(1, kKeyTimeoutMs) == S_OK) {
		_frameUsable = true;
	}
}

void VideoPlayer::EndFrame()
{
	if (_shared && _frameUsable) {
		_gameMutex->ReleaseSync(0);
		_turn = Turn::kDecoder;
	}
	_frameUsable = false;
}

void VideoPlayer::CopyThroughCPU()
{
	_decContext->CopyResource(_decStaging.Get(), _decTexture.Get());

	D3D11_MAPPED_SUBRESOURCE src{};
	if (FAILED(_decContext->Map(_decStaging.Get(), 0, D3D11_MAP_READ, 0, &src))) {
		return;
	}
	D3D11_MAPPED_SUBRESOURCE dst{};
	if (SUCCEEDED(_gameContext->Map(_gameTexture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &dst))) {
		const auto rowBytes = static_cast<std::size_t>(_width) * 4;
		const auto* from = static_cast<const std::uint8_t*>(src.pData);
		auto*       to = static_cast<std::uint8_t*>(dst.pData);
		for (std::uint32_t y = 0; y < _height; ++y) {
			std::memcpy(to + y * dst.RowPitch, from + y * src.RowPitch, rowBytes);
		}
		_gameContext->Unmap(_gameTexture.Get(), 0);
		_hasFrame = true;
	}
	_decContext->Unmap(_decStaging.Get(), 0);
}

void VideoPlayer::SetVolume(float a_volume)
{
	if (_engine) {
		_engine->SetVolume(std::clamp(static_cast<double>(a_volume), 0.0, 1.0));
	}
}

bool VideoPlayer::HasEnded() const
{
	return (_notify && _notify->ended.load()) || (_engine && _engine->IsEnded());
}

bool VideoPlayer::HasFailed() const
{
	return (_notify && _notify->failed.load()) || _targetsFailed;
}

double VideoPlayer::Position() const
{
	return _engine ? _engine->GetCurrentTime() : 0.0;
}

double VideoPlayer::Duration() const
{
	return _engine ? _engine->GetDuration() : 0.0;
}

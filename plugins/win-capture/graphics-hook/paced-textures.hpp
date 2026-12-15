#pragma once

#include "graphics-hook.h"

/* The original texture belongs to the caller. The additional textures
 * are used only after OBS confirms that it opened the entire ring. */
struct paced_textures {
	ID3D11Texture2D *extra[PACING_SLOTS - 1];
	paced_shtex *ring;
	uint32_t sequence;
	pacing_gate gate;

	void release()
	{
		for (auto &tex : extra) {
			if (tex)
				tex->Release();
			tex = nullptr;
		}
		ring = nullptr;
		sequence = 0;
		gate = {};
	}

	bool init(shtex_data **info, HWND window, ID3D11Device *device, ID3D11Texture2D *first, HANDLE handle,
		  DXGI_FORMAT format)
	{
		D3D11_TEXTURE2D_DESC desc;
		first->GetDesc(&desc);
		bool requested = global_hook_info->reserved[0] == PACING_MAGIC;
		uint32_t handles[PACING_SLOTS - 1] = {};
		for (uint32_t i = 0; requested && i < PACING_SLOTS - 1; ++i) {
			IDXGIResource *resource = nullptr;
			HANDLE shared = nullptr;
			if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &extra[i])) &&
			    SUCCEEDED(extra[i]->QueryInterface(IID_PPV_ARGS(&resource)))) {
				const HRESULT hr = resource->GetSharedHandle(&shared);
				resource->Release();
				if (SUCCEEDED(hr) && shared) {
					handles[i] = HandleToULong(shared);
					continue;
				}
			}
			hlog("Frame pacing: texture allocation failed, using single texture");
			release();
			requested = false;
		}
		if (!capture_init_paced(info, window, desc.Width, desc.Height, format, false, (uintptr_t)handle,
					requested ? handles : nullptr))
			return false;
		if (requested)
			ring = reinterpret_cast<paced_shtex *>(*info);
		return true;
	}

	/* Never wait on the game thread. Publish only after the command
	 * has been submitted to the driver, including the D3D11On12 release. */
	ID3D11Texture2D *begin(ID3D11Texture2D *first, bool &buffered)
	{
		buffered = ring && InterlockedCompareExchange(&ring->enabled, 0, 0);
		if (!buffered)
			return first;
		const uint32_t slot = (sequence + 1) % PACING_SLOTS;
		if (InterlockedCompareExchange(&ring->busy[slot], 1, 0))
			return nullptr;
		return slot ? extra[slot - 1] : first;
	}

	void publish()
	{
		++sequence;
		InterlockedExchange(&ring->latest, (LONG)sequence);
		InterlockedExchange(&ring->busy[sequence % PACING_SLOTS], 0);
		if (sequence == 2)
			InterlockedExchange(&ring->ready, 1);
	}
};

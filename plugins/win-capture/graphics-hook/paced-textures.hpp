#pragma once

#include "graphics-hook.h"

/* The original texture belongs to the caller. The additional textures
 * are used only after OBS confirms that it opened the entire ring. */
struct paced_textures {
	ID3D11Texture2D *extra[PACING_SLOTS];
	IDXGIKeyedMutex *mutex[PACING_SLOTS];
	uint64_t key[PACING_SLOTS];
	paced_shtex *ring;
	uint32_t sequence;
	pacing_gate gate;

	void release()
	{
		for (auto &lock : mutex) {
			if (lock)
				lock->Release();
			lock = nullptr;
		}
		for (auto &value : key)
			value = 0;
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
		  DXGI_FORMAT format, bool keyed = false)
	{
		D3D11_TEXTURE2D_DESC desc;
		first->GetDesc(&desc);
		bool requested = global_hook_info->reserved[0] == PACING_MAGIC;
		/* Preserve an unkeyed fallback until OBS opens every shared slot. */
		if (keyed)
			desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
		uint32_t handles[PACING_SLOTS] = {};
		for (uint32_t i = keyed ? 0 : 1; requested && i < PACING_SLOTS; ++i) {
			IDXGIResource *resource = nullptr;
			HANDLE shared = nullptr;
			if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &extra[i])) &&
			    (!keyed || SUCCEEDED(extra[i]->QueryInterface(IID_PPV_ARGS(&mutex[i])))) &&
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
		if (InterlockedCompareExchange(&ring->sync_failed, 0, 0)) {
			paced_event(ring, &gate, PACING_SYNC_FAILED);
			return nullptr;
		}
		if (InterlockedCompareExchange(&ring->busy[slot], 1, 0)) {
			paced_event(ring, &gate, PACING_BUSY_SLOT);
			return nullptr;
		}
		if (mutex[slot]) {
			/* CPU ownership alone does not order work on two GPU contexts.
			 * Reclaim with the last published key even if OBS skipped this frame. */
			const HRESULT hr = mutex[slot]->AcquireSync(key[slot], 0);
			if (hr != S_OK) {
				paced_event(ring, &gate, hr == WAIT_TIMEOUT ? PACING_KEY_TIMEOUT : PACING_SYNC_FAILED);
				if (hr == WAIT_TIMEOUT)
					InterlockedIncrement(&ring->write_timeouts);
				else
					InterlockedExchange(&ring->sync_failed, 1);
				InterlockedExchange(&ring->busy[slot], 0);
				return nullptr;
			}
		}
		return extra[slot] ? extra[slot] : first;
	}

	void publish()
	{
		const uint32_t next = sequence + 1;
		const uint32_t slot = next % PACING_SLOTS;
		if (mutex[slot]) {
			if (mutex[slot]->ReleaseSync(pacing_key(next)) != S_OK) {
				paced_event(ring, &gate, PACING_SYNC_FAILED);
				InterlockedExchange(&ring->sync_failed, 1);
				InterlockedExchange(&ring->busy[slot], 0);
				return;
			}
			key[slot] = pacing_key(next);
		}
		paced_stamp(ring, next, gate.present_ns);
		sequence = next;
		paced_mark_publish(ring, sequence);
		InterlockedExchange(&ring->latest, (LONG)sequence);
		InterlockedExchange(&ring->busy[slot], 0);
		if (sequence == 2)
			InterlockedExchange(&ring->ready, 1);
	}
};

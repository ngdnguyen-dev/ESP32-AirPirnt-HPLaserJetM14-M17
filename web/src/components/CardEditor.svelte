<script lang="ts">
  import Camera from '@lucide/svelte/icons/camera';
  import FolderOpen from '@lucide/svelte/icons/folder-open';
  import Crop from '@lucide/svelte/icons/crop';
  import X from '@lucide/svelte/icons/x';
  import LoaderCircle from '@lucide/svelte/icons/loader-circle';
  import RectangleHorizontal from '@lucide/svelte/icons/rectangle-horizontal';
  import RectangleVertical from '@lucide/svelte/icons/rectangle-vertical';
  import Modal from './Modal.svelte';
  import CropEditor from './CropEditor.svelte';
  import ItemThumb from './ItemThumb.svelte';
  import { detectContent, fitAspect } from '../lib/autocrop';
  import { CARD_MM } from '../lib/layout';
  import { renderRef, refSize, updateItem, work, type Item, type PageRef } from '../lib/process.svelte';
  import { addFile, isSupported, type StoredFile } from '../lib/files.svelte';
  import { pickFiles, toast } from '../lib/ui.svelte';
  import { t } from '../lib/i18n.svelte';

  type Card = Extract<Item, { kind: 'card' }>;
  let { id, onclose }: { id: string; onclose: () => void } = $props();

  const card = $derived(work.items.find((i) => i.id === id) as Card | undefined);
  const aspect = $derived(card?.vertical ? CARD_MM.h / CARD_MM.w : CARD_MM.w / CARD_MM.h);
  let busySide = $state<'' | 'front' | 'back'>('');
  let editing = $state<'' | 'front' | 'back'>('');
  let frontInput = $state<HTMLInputElement>();
  let backInput = $state<HTMLInputElement>();

  function set(side: 'front' | 'back', ref: PageRef | null) {
    updateItem(id, (it) => ({ ...(it as Card), [side]: ref }));
  }

  async function autoRef(f: StoredFile): Promise<PageRef> {
    const ref: PageRef = { fileId: f.id, page: 0, rot: 0, crop: null };
    const sz = await refSize(ref);
    const c = sz && (await renderRef(ref, 500 / Math.max(sz.w, sz.h)));
    if (!c) return ref;
    let rot = ref.rot;
    const ctx = c.getContext('2d', { willReadFrequently: true })!;
    const box = detectContent(ctx.getImageData(0, 0, c.width, c.height).data, c.width, c.height);
    if (!box) return ref;
    const found = (box.w * c.width) / (box.h * c.height);
    let b = box;
    if ((found > 1) !== (aspect > 1)) {
      rot = 90;
      b = { x: 1 - box.y - box.h, y: box.x, w: box.h, h: box.w };
      return { ...ref, rot, crop: fitAspect(b, aspect, c.height, c.width) };
    }
    return { ...ref, crop: fitAspect(b, aspect, c.width, c.height) };
  }

  async function fromFiles(side: 'front' | 'back') {
    const [f] = await pickFiles(side === 'front' ? t('ce_pick_front') : t('ce_pick_back'), false);
    if (f) {
      busySide = side;
      try {
        set(side, await autoRef(f));
      } finally {
        busySide = '';
      }
    }
  }

  async function onUpload(side: 'front' | 'back', e: Event) {
    const el = e.target as HTMLInputElement;
    const file = el.files?.[0];
    el.value = '';
    if (!file) return;
    if (!isSupported(file.type, file.name)) return toast(t('pr_only_pdf_img'), 'error');
    busySide = side;
    try {
      const f = await addFile({ name: file.name, blob: file, source: 'upload' });
      set(side, await autoRef(f));
    } catch (err) {
      toast(`${t('pr_cannot_open')} ${file.name}: ${(err as Error).message}`, 'error');
    } finally {
      busySide = '';
    }
  }

  function turn() {
    updateItem(id, (it) => ({ ...(it as Card), vertical: !(it as Card).vertical }));
  }
</script>

{#if card}
  <Modal title={t('ce_title')} {onclose} wide>
    <div class="layout">
      <div class="sides">
        <p class="muted small">{t('ce_desc')}</p>
        {#each ['front', 'back'] as const as side}
          {@const ref = card[side]}
          <div class="side card">
            <div class="row">
              <h3 class="grow">{side === 'front' ? t('ce_front') : t('ce_back')}</h3>
              {#if ref}
                <button class="icon-btn" onclick={() => (editing = side)} aria-label={t('pc_crop')} title={t('pc_crop')}><Crop size={18} /></button>
                <button class="icon-btn" onclick={() => set(side, null)} aria-label={t('pc_remove')} title={t('pc_remove')}><X size={18} /></button>
              {/if}
            </div>
            <div class="slot" style:aspect-ratio={aspect}>
              {#if busySide === side}
                <div class="center muted"><LoaderCircle class="spin" /> {t('ce_processing')}</div>
              {:else if ref}
                <ItemThumb item={{ id: `${id}-${side}`, kind: 'page', ref }} max={300} />
              {:else}
                <div class="center muted small">{t('ce_not_set')}</div>
              {/if}
            </div>
            <div class="row wrap">
              <button
                class="btn primary"
                onclick={() => (side === 'front' ? frontInput?.click() : backInput?.click())}
                disabled={!!busySide}
                ><Camera size={17} /> {t('ce_photo_upload')}</button
              >
              <button class="btn" onclick={() => fromFiles(side)} disabled={!!busySide}><FolderOpen size={17} /> {t('ce_from_files')}</button>
            </div>
          </div>
        {/each}
        <input bind:this={frontInput} type="file" accept="image/*,application/pdf" hidden onchange={(e) => onUpload('front', e)} />
        <input bind:this={backInput} type="file" accept="image/*,application/pdf" hidden onchange={(e) => onUpload('back', e)} />
      </div>
      <div class="sheet">
        <div class="page"><ItemThumb item={card} max={420} /></div>
        <button class="btn ghost" onclick={turn}>
          {#if card.vertical}<RectangleHorizontal size={17} /> {t('ce_landscape')}{:else}<RectangleVertical size={17} /> {t('ce_portrait')}{/if}
        </button>
      </div>
    </div>
    {#snippet footer()}
      <button class="btn primary" onclick={onclose}>{t('fl_done')}</button>
    {/snippet}
  </Modal>

  {#if editing && card[editing]}
    {@const side = editing}
    <CropEditor
      ref={card[side]!}
      {aspect}
      title={side === 'front' ? t('ce_adjust_front') : t('ce_adjust_back')}
      onsave={(r) => set(side, r)}
      onclose={() => (editing = '')}
    />
  {/if}
{/if}

<style>
  .layout {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 22px;
    padding: 20px;
  }
  .sides {
    display: grid;
    gap: 14px;
    align-content: start;
  }
  .side {
    display: grid;
    gap: 10px;
    padding: 14px;
    box-shadow: none;
  }
  .slot {
    display: grid;
    place-items: center;
    background: var(--surface-3);
    border-radius: 10px;
    padding: 8px;
    max-height: 190px;
    width: 100%;
  }
  .center {
    display: flex;
    gap: 8px;
    align-items: center;
  }
  .sheet {
    display: grid;
    gap: 10px;
    justify-items: center;
    align-content: start;
    background: var(--surface-3);
    border-radius: var(--radius);
    padding: 20px;
  }
  .page {
    width: 100%;
    max-width: 340px;
    aspect-ratio: 210 / 297;
  }
  @media (max-width: 760px) {
    .layout {
      grid-template-columns: 1fr;
      padding: 14px;
    }
    .page {
      max-width: 220px;
    }
  }
</style>

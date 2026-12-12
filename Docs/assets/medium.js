/* ==========================================================================
   Ardashir Engineering — Shared Editorial Runtime
   Theme toggle, scroll reading progress, sticky TOC active tracking,
   and instant client-side article/topic search (works offline & GitHub Pages).
   ========================================================================== */

(function () {
  'use strict';

  const STORIES = [
    {
      path: 'stories/01-mental-model.html',
      tier: 'Tier 0 · Mental Model',
      title: 'How Ardashir Thinks About a GPU Frame',
      read: '6 min read',
      desc: 'The 10,000-foot picture: 4-layer architecture, transactional authoring, revision caching, compilation, and multi-queue retirement.',
      keywords: 'overview architecture layers frame lifecycle authoring compile submit wait modules ssot'
    },
    {
      path: 'stories/02-backend-architecture.html',
      tier: 'Tier 1 · Backend Architecture',
      title: 'Inside ArdaBackend: One Facade, Four Native Worlds',
      read: '9 min read',
      desc: 'Public RHI facade vs provider boundary, zero-virtual-cast downcasting, lifetime tracking, in-flight PSO deduplication, PSOCACHE disk layout, and DXC sidecar locking.',
      keywords: 'backend rhi facade provider vulkan d3d12 unreal pso cache fnv1a dxc shader permutation sidecar arda-key'
    },
    {
      path: 'stories/03-graph-and-inductor-overview.html',
      tier: 'Tier 1 · Graph & Inductor',
      title: 'From C++ Edits to GPU Batches: The Life of a Dependency Graph',
      read: '9 min read',
      desc: 'Generational graph handles with shared lineage, concurrent edit cloning & merging, FNV-1a revision LRU caching, zero-virtual CRTP nodes, and the 18-rule Inductor conveyor belt.',
      keywords: 'graph directed handle lineage edit commit merge revision lru crtp node parameters reflection preprocess compile rules'
    },
    {
      path: 'stories/04-native-compute-and-unreal.html',
      tier: 'Tier 1 · Compute, Trace & Unreal',
      title: 'Bridging Worlds: CUDA, CiG, NVAPI, Unreal Insights, and Unreal Engine',
      read: '9 min read',
      desc: 'Ordered native compute route resolution, ARDANK01 kernel archives, D3D12 CiG vs Vulkan segmented handoffs, PixelSort walkthrough, 2CRT .utrace protocol, and ArdaUnrealCore.dll.',
      keywords: 'cuda cig nvapi native compute ardakernels pixelsort utrace trace 2crt protocol 7 unreal dll rtti scope'
    },
    {
      path: 'stories/05-backend-states-sync-descriptors.html',
      tier: 'Tier 2 · Backend Deep Dive',
      title: 'States, Barriers, Timelines, and Descriptors: Driving Vulkan & D3D12',
      read: '11 min read',
      desc: 'Exact state-to-Vulkan/D3D12 mapping tables, subresource commit-on-submit, 64-bit submission receipts, 3 Vulkan descriptor models vs D3D12 heaps, lease caching, and sparse intervals.',
      keywords: 'states barriers qfot vulkan d3d12 sync timeline fence receipt bit packing descriptor heap buffer freelist allocator sparse tiled'
    },
    {
      path: 'stories/06-inductor-hazards-and-scheduling.html',
      tier: 'Tier 2 · Compiler Deep Dive',
      title: 'Inside ArdaInductor: 1D Sweep-Line Hazards, Schedule Search, and Multi-Queue Offloading',
      read: '11 min read',
      desc: 'Subgraph expansion, graphics stage fusion, 1D sweep-line RAW/WAR/WAW derivation, dead-node culling, 4-phase schedule search, async compute chain offloading, and draw instancing.',
      keywords: 'inductor sweep line hazards raw war waw bindless culling liveness schedule search kahn critical path async compute batching instancing'
    },
    {
      path: 'stories/07-memory-aliasing-and-packing.html',
      tier: 'Tier 2 · Memory Deep Dive',
      title: 'Fitting More Into VRAM: Best-Fit Heap Growth, Alias Proofs, and Barrier Lowering',
      read: '10 min read',
      desc: 'How DescribeArdaMemory qualifies resources, PlanArdaMemory packs transient heaps with minimum growth, happens-before proofs prevent cross-queue races, and synthetic activate/retire passes emit barriers.',
      keywords: 'memory planner aliasing packing best fit heap growth offset barrier activate retire discard vram budget footprint'
    },
    {
      path: 'stories/08-runtime-deployment-and-packages.html',
      tier: 'Tier 2 · Runtime & Deployment',
      title: 'Deployment, Multi-Frame Execution, and Portable GPU Packages',
      read: '10 min read',
      desc: 'Cold vs warm materialization, automatic descriptor/index patching, 6-step RecordPass execution, FArdaDependencyFrameTicket retirement, async readbacks, and .ardagpu / .ardastate / RDAGRAPH formats.',
      keywords: 'deployment runtime materialization bindings recordpass frame ticket retirement readback inter-graph ardagpu ardastate rdagraph serialization package'
    }
  ];

  function getRootPrefix() {
    const attr = document.documentElement.getAttribute('data-root');
    return attr ? attr : '';
  }

  /* ---------- Theme persistence ---------- */
  function initTheme() {
    const saved = localStorage.getItem('arda-docs-theme');
    const prefersDark = window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches;
    const theme = saved || (prefersDark ? 'dark' : 'light');
    applyTheme(theme);

    const btn = document.getElementById('theme-toggle');
    if (btn) {
      btn.addEventListener('click', function () {
        const next = document.documentElement.getAttribute('data-theme') === 'dark' ? 'light' : 'dark';
        localStorage.setItem('arda-docs-theme', next);
        applyTheme(next);
      });
    }
  }

  function applyTheme(theme) {
    document.documentElement.setAttribute('data-theme', theme);
    const btn = document.getElementById('theme-toggle');
    if (btn) {
      btn.textContent = theme === 'dark' ? '☀ Light' : '☾ Dark';
      btn.setAttribute('aria-label', 'Switch to ' + (theme === 'dark' ? 'light' : 'dark') + ' theme');
    }
  }

  /* ---------- Reading Progress Bar ---------- */
  function initProgress() {
    const bar = document.getElementById('read-progress');
    if (!bar) return;
    function update() {
      const h = document.documentElement;
      const max = h.scrollHeight - h.clientHeight;
      const pct = max > 0 ? Math.min(100, Math.max(0, (h.scrollTop / max) * 100)) : 0;
      bar.style.width = pct.toFixed(1) + '%';
    }
    window.addEventListener('scroll', update, { passive: true });
    update();
  }

  /* ---------- Sticky Right-Rail TOC ---------- */
  function initToc() {
    const toc = document.getElementById('rail-toc');
    const body = document.querySelector('.story-body');
    if (!toc || !body) return;
    const headings = Array.from(body.querySelectorAll('h2[id]'));
    if (!headings.length) return;

    const list = document.createElement('div');
    headings.forEach(function (h) {
      const a = document.createElement('a');
      a.href = '#' + h.id;
      a.textContent = h.textContent;
      list.appendChild(a);
    });
    toc.appendChild(list);

    const links = Array.from(toc.querySelectorAll('a'));
    function onScroll() {
      let current = headings[0].id;
      const offset = 120;
      for (let i = 0; i < headings.length; i++) {
        if (headings[i].getBoundingClientRect().top <= offset) {
          current = headings[i].id;
        }
      }
      links.forEach(function (a) {
        a.classList.toggle('active', a.getAttribute('href') === '#' + current);
      });
    }
    window.addEventListener('scroll', onScroll, { passive: true });
    onScroll();
  }

  /* ---------- Quick Search Modal ---------- */
  function initSearch() {
    const trigger = document.getElementById('search-trigger');
    if (!trigger) return;

    const backdrop = document.createElement('div');
    backdrop.className = 'search-backdrop';
    backdrop.setAttribute('role', 'dialog');
    backdrop.setAttribute('aria-modal', 'true');
    backdrop.innerHTML =
      '<div class="search-dialog">' +
        '<div class="search-input-wrap">' +
          '<span style="color:var(--ink-faint);font-size:15px">⌕</span>' +
          '<input id="arda-search-input" type="search" placeholder="Search stories, algorithms, structs (e.g. sweep-line, aliasing, utrace, CiG)…" autocomplete="off" />' +
          '<span class="kbd-hint">ESC</span>' +
        '</div>' +
        '<div class="search-results" id="arda-search-results"></div>' +
      '</div>';
    document.body.appendChild(backdrop);

    const input = backdrop.querySelector('#arda-search-input');
    const results = backdrop.querySelector('#arda-search-results');
    const prefix = getRootPrefix();

    function render(query) {
      const q = (query || '').trim().toLowerCase();
      const tokens = q ? q.split(/\s+/) : [];
      const matched = STORIES.filter(function (s) {
        if (!tokens.length) return true;
        const hay = (s.tier + ' ' + s.title + ' ' + s.desc + ' ' + s.keywords).toLowerCase();
        return tokens.every(function (t) { return hay.indexOf(t) !== -1; });
      });

      if (!matched.length) {
        results.innerHTML = '<div style="padding:20px;color:var(--ink-muted);font-size:14px;text-align:center">No matching stories found.</div>';
        return;
      }

      results.innerHTML = matched.map(function (s) {
        return '<a class="search-item" href="' + prefix + s.path + '">' +
          '<div class="search-item-meta">' + s.tier + ' · ' + s.read + '</div>' +
          '<div class="search-item-title">' + s.title + '</div>' +
          '<div class="search-item-desc">' + s.desc + '</div>' +
        '</a>';
      }).join('');
    }

    function open() {
      backdrop.classList.add('open');
      render('');
      input.value = '';
      setTimeout(function () { input.focus(); }, 20);
    }

    function close() {
      backdrop.classList.remove('open');
    }

    trigger.addEventListener('click', open);
    backdrop.addEventListener('click', function (e) {
      if (e.target === backdrop) close();
    });
    input.addEventListener('input', function () { render(input.value); });

    document.addEventListener('keydown', function (e) {
      if (e.key === 'Escape' && backdrop.classList.contains('open')) {
        close();
      } else if (e.key === '/' && !backdrop.classList.contains('open') &&
          !/INPUT|TEXTAREA|SELECT/.test((document.activeElement && document.activeElement.tagName) || '')) {
        e.preventDefault();
        open();
      }
    });
  }

  document.addEventListener('DOMContentLoaded', function () {
    initTheme();
    initProgress();
    initToc();
    initSearch();
  });
})();

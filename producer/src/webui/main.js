import {confirmAction, createPopup, enhanceAllSelects, enhanceSelect, setSelectValue, syncSelect} from './vivid-controls.mjs';
import {createUpscaleEditor, upscaleOptionLabel, upscaleStatusText, upscaleStrings} from './upscale.mjs';
import {createWallpaperLibrary} from './wallpaper-library.mjs';
import {applyProjectMetadata, iconButton, projectActions} from './playlist-library.mjs';
import {createSmartPlaylists, playlistStrings} from './smart-playlists.mjs';
import {reportDraft, reportEmail, wallpaperDiagnostics, workshopId} from './wallpaper-report.mjs';
import {createWorkshop, workshopStrings} from './workshop.mjs';

const dom = {
  statusText: document.querySelector('#statusText'),
  gpuWarning: document.querySelector('#gpuWarning'),
  refreshButton: document.querySelector('#refreshButton'),
  themeButton: document.querySelector('#themeButton'),
  languageSelect: document.querySelector('#languageSelect'),
  resetDefaultsButton: document.querySelector('#resetDefaultsButton'),
  displayButton: document.querySelector('#displayButton'),
  displayModal: document.querySelector('#displayModal'),
  displayModalCloseButton: document.querySelector('#displayModalCloseButton'),
  displayModeSelect: document.querySelector('#displayModeSelect'),
  displayCanvas: document.querySelector('#displayCanvas'),
  displayEmpty: document.querySelector('#displayEmpty'),
  displayChangeWallpaperButton: document.querySelector('#displayChangeWallpaperButton'),
  displayScreenshotButton: document.querySelector('#displayScreenshotButton'),
  displayScreenshotStatus: document.querySelector('#displayScreenshotStatus'),
  displayRemoveWallpaperButton: document.querySelector('#displayRemoveWallpaperButton'),
  views: [...document.querySelectorAll('.view')],
  settingsButton: document.querySelector('#settingsButton'),
  settingsBackButton: document.querySelector('#settingsBackButton'),
  browseLayout: document.querySelector('.browse-layout'),
  inspectorBackButton: document.querySelector('#inspectorBackButton'),
  projectSearch: document.querySelector('#projectSearch'),
  projectSort: document.querySelector('#projectSort'),
  typeFilters: [...document.querySelectorAll('.typeFilter')],
  dynamicFilters: document.querySelector('#dynamicFilters'),
  filterDropdownButton: document.querySelector('#filterDropdownButton'),
  filterDropdown: document.querySelector('#filterDropdown'),
  projectCount: document.querySelector('#projectCount'),
  favoritesToggle: document.querySelector('#favoritesToggle'),
  projectColumn: document.querySelector('.project-column'),
  projectGrid: document.querySelector('#projectGrid'),
  projectEmpty: document.querySelector('#projectEmpty'),
  inspectorTitle: document.querySelector('#inspectorTitle'),
  inspector: document.querySelector('.inspector'),
  inspectorSubtitle: document.querySelector('#inspectorSubtitle'),
  inspectorType: document.querySelector('#inspectorType'),
  inspectorReport: document.querySelector('#inspectorReport'),
  inspectorPreview: document.querySelector('#inspectorPreview'),
  inspectorProperties: document.querySelector('#inspectorProperties'),
  playbackControls: document.querySelector('#playbackControls'),
  wallpaperControls: document.querySelector('#wallpaperControls'),
  library: document.querySelector('#wallpaperLibrary'),
  sceneAssetsDirectory: document.querySelector('#sceneAssetsDirectory'),
  sceneAssetsResolved: document.querySelector('#sceneAssetsResolved'),
  sceneAssetsChoose: document.querySelector('#sceneAssetsChoose'),
  sceneAssetsApply: document.querySelector('#sceneAssetsApply'),
  sceneAssetsAuto: document.querySelector('#sceneAssetsAuto'),
  errorDialog: document.querySelector('#errorDialog'),
  errorDetails: document.querySelector('#errorDetails'),
  errorHint: document.querySelector('#errorHint'),
  errorSettings: document.querySelector('#errorSettings'),
  errorReports: document.querySelector('#errorReports'),
  reportDialog: document.querySelector('#reportDialog'),
  reportProject: document.querySelector('#reportProject'),
  reportSubject: document.querySelector('#reportSubject'),
  reportDescription: document.querySelector('#reportDescription'),
  reportDiagnostics: document.querySelector('#reportDiagnostics'),
  reportPrivacy: document.querySelector('#reportPrivacy'),
  reportLength: document.querySelector('#reportLength'),
  reportStatus: document.querySelector('#reportStatus'),
  reportCopy: document.querySelector('#reportCopy'),
  reportManualCopy: document.querySelector('#reportManualCopy'),
  reportMail: document.querySelector('#reportMail'),
  reportGithub: document.querySelector('#reportGithub'),
  reportClose: document.querySelector('#reportClose'),
  settingsNav: document.querySelector('#settingsNav'),
  settingsCategory: document.querySelector('#settingsCategory'),
  settingsForm: document.querySelector('#settingsForm'),
  stateDetails: document.querySelector('.state-details'),
  stateOutput: document.querySelector('#stateOutput'),
};

const app = {
  state: {},
  environment: {},
  global: {},
  projectRequest: 0,
  projects: [],
  projectByPath: new Map(),
  browserFilterState: null,
  selectedProject: null,
  selectionRequest: 0,
  settledSelectionRequest: 0,
  selectedOverrides: {},
  propertySections: [],
  settingControls: new Map(),
  configTimers: new Map(),
  propertyTimer: 0,
  pendingPropertyEdit: null,
  projectCards: new Map(),
  projectRenderHandle: null,
  stateOutputDirty: true,
  stateOutputRenderHandle: null,
  populatingSettings: false,
  inspectorOpen: false,
  inspectorTarget: null,
  playbackEdits: new Map(),
  displayModalOpen: false,
  screenshotPending: false,
  assetRequest: 0,
  rendererErrors: new Map(),
  errorReports: [],
  statusRequestPending: false,
  playlistTimer: 0,
  statusError: '',
  locale: 'en',
  themeMode: 'system',
  statusLocalization: null,
};

const wideBrowseQuery = window.matchMedia('(min-width: 1081px)');
const systemThemeQuery = window.matchMedia('(prefers-color-scheme: dark)');

const localeStorageKey = 'vivid-webui-locale';
const themeStorageKey = 'vivid-webui-theme-mode';
const projectRenderBatchSize = 48;
const projectRenderIdleTimeoutMs = 80;
const slowWorkLogThresholdMs = 50;

/*
 * Keep WebUI chrome translations centralized so language support stays an
 * additive concern. Wallpaper project metadata comes from user/workshop files
 * and is intentionally rendered as authored instead of being translated here.
 */
const TRANSLATIONS = {
  en: {
    ...playlistStrings.en,
    ...upscaleStrings.en,
    ...workshopStrings.en,
    'action.backToBrowse': 'Back to browse',
    'action.changeWallpaper': 'Change Wallpaper',
    'action.downloadScreenshot': 'Download Screenshot',
    'action.removeWallpaper': 'Remove Wallpaper',
    'action.chooseDisplay': 'Choose display',
    'action.close': 'Close',
    'action.cancel': 'Cancel',
    'action.hideProperties': 'Hide properties',
    'action.openWallpaperSettings': 'Configure wallpaper',
    'action.previewTransition': 'Preview wallpaper transition',
    'action.refresh': 'Refresh',
    'action.addRule': 'Add rule',
    'rule.condition': 'Application condition',
    'rule.playback': 'Playback action',
    'action.removeRule': 'Remove rule',
    'action.restoreDefaults': 'Restore Defaults',
    'action.showProperties': 'Show properties',
    'aria.browseWallpapers': 'Browse wallpapers',
    'aria.mainViews': 'Main views',
    'aria.metadataFilters': 'Wallpaper metadata filters',
    'aria.producerSettings': 'Producer settings',
    'aria.wallpaperFilters': 'Wallpaper filters',
    'aria.wallpaperGrid': 'Wallpaper grid',
    'aria.wallpaperProperties': 'Wallpaper properties',
    'count.wallpapers': '{count} wallpaper{plural}',
    'confirm.restoreDefaults': 'Reset all settings and remove your playlists, favorites and personal tags?',
    'display.canvas': 'Displays',
    'display.empty': 'No connected displays reported by the producer.',
    'display.menu': 'Display actions',
    'display.mode': 'Display mode',
    'display.muted': 'Muted',
    'display.primary': 'Primary',
    'display.capturing': 'Capturing…',
    'display.frameUnavailable': 'No wallpaper frame is ready on this display. Try again once it appears.',
    'display.captureBusy': 'Another screenshot is in progress. Try again in a moment.',
    'display.captureFailed': 'Could not download the wallpaper screenshot. Check the connection to Vivid and try again.',
    'display.setPrimary': 'Set as primary display',
    'display.subtitle': 'Wallpaper changes apply to the highlighted display.',
    'display.title': 'Choose Display',
    'display.toggleMute': 'Mute wallpaper',
    'empty.noConfigurableProperties': 'This wallpaper has no built-in settings.',
    'empty.noMatches': 'No wallpapers match the current filters.',
    'empty.setLibrary': 'Add a Steam library, local folder or video file in Settings.',
    'empty.noProjects': 'No wallpapers found. Check the sources in Settings and refresh.',
    'filter.contentRating': 'Content Rating',
    'filter.tags': 'Tags',
    'filter.type': 'Type',
    'gpu.unavailable': 'Vivid found no usable Vulkan GPU. Check your graphics driver and access to /dev/dri.',
    'gpu.missingNvidiaExtension': 'No usable Vulkan GPU. Flatpak did not mount {extension} for the running NVIDIA driver. Run flatpak update on the host, then restart Vivid.',
    'inspector.noneSelected': 'No wallpaper selected',
    'inspector.wallpaper': 'Wallpaper',
    'inspector.playback': 'Playback and display',
    'inspector.properties': 'Wallpaper properties',
    'inspector.inherit': 'Global',
    'inspector.mutedDisplay': 'Audio is muted for this display.',
    'settingOption.mute.true': 'On',
    'settingOption.mute.false': 'Off',
    'label.filter': 'Filter',
    'label.language': 'Language',
    'label.search': 'Search',
    'label.sort': 'Sort',
    'label.theme': 'Theme',
    'option.auto': 'Auto',
    'option.unavailable': '{value} (unavailable)',
    'placeholder.search': 'Search wallpapers, tags, or project names',
    'project.subtitle': '{type} - {detail}',
    'project.untitled': 'Untitled',
    'rating.Everyone': 'Everyone',
    'rating.Mature': 'Mature',
    'rating.Questionable': 'Questionable',
    'report.action': 'Report issue',
    'report.wallpaper': 'Report an issue with {title}',
    'report.title': 'Report a wallpaper issue',
    'report.subject': 'Title',
    'report.defaultSubject': '[Vivid] {type} wallpaper issue',
    'report.description': 'What went wrong?',
    'report.placeholder': 'What did you see, and how can we reproduce it? For example, the screen stays black but the audio plays.',
    'report.diagnostics': 'Diagnostics (editable)',
    'report.privacy': 'Review the draft before sending. GitHub issues are public. Email goes to {email}.',
    'report.copy': 'Copy report',
    'report.copied': 'Report copied.',
    'report.manualCopy': 'Copy the selected text manually.',
    'report.longMail': 'The email link can only fill in the title. Copy the report first and paste it into the email.',
    'report.longBoth': 'These links can only fill in the title. Copy the report first and paste it into the draft.',
    'report.mail': 'Draft email',
    'report.github': 'New GitHub issue',
    'reset.defaultsDescription': 'Reset global and wallpaper settings, including playlists, favorites and personal tags.',
    'section.library': 'Library & playlists',
    'section.playback': 'Playback',
    'section.developer': 'Developer',
    'section.experimental': 'Experimental',
    'section.general': 'General Settings',
    'section.producerState': 'Producer State',
    'section.scene': 'Scene Settings',
    'sceneAssets.help': 'Files in the wallpaper take priority. Other resources, including textures and fonts, come from one directory. Leave it blank to look for Wallpaper Engine assets in Steam.',
    'setting.scene-shader-source.name': 'Shader source',
    'settingOption.scene-shader-source.builtin': 'Built-in',
    'settingOption.scene-shader-source.library': 'Resource library',
    'sceneAssets.directory': 'Resource directory',
    'sceneAssets.placeholder': 'Automatic or /path/to/assets',
    'sceneAssets.choose': 'Choose directory',
    'sceneAssets.choosing': 'Choosing…',
    'sceneAssets.chooseError': 'Could not select the resource directory. Make sure a desktop file chooser is available, or enter a readable path manually. {error}',
    'sceneAssets.apply': 'Apply directory',
    'sceneAssets.auto': 'Use Steam',
    'sceneAssets.detected': 'Found {path}',
    'sceneAssets.selected': 'Using {path}',
    'sceneAssets.missing': 'No shared directory found. Wallpapers that include all required files can still run.',
    'sceneAssets.noLibrary': 'Library shaders are selected, but no resource directory was found. Set a Steam library or enter a resource directory.',
    'error.title': 'Something went wrong',
    'error.settings': 'Open Scene Settings',
    'error.directory': 'Choose a folder containing materials, fonts or shaders. In Flatpak, use “Choose directory” to grant access. Leave it blank to use Steam.',
    'error.builtin': 'Vivid could not load a built-in shader. Try library shaders if your resource directory includes them.',
    'error.library': 'Check that the resource directory includes the required shader and its dependencies, or try built-in shaders.',
    'error.asset': 'Check the wallpaper files and the selected resource directory for the file below.',
    'section.web': 'Web Settings',
    'library.title': 'Wallpaper Library',
    'library.addSource': 'Add source',
    'library.empty': 'No wallpaper sources yet',
    'library.emptyHint': 'Add a Steam library, local folder or video file.',
    'library.steam': 'Steam library',
    'library.steamHint': 'Workshop, default and custom wallpapers',
    'library.folder': 'Local folder',
    'library.folderHint': 'One project or the projects and videos directly inside a folder',
    'library.video': 'Local video file',
    'library.videoHint': 'MP4, M4V, MOV, MKV and WebM',
    'library.videoFolder': 'Local video · {folder}',
    'library.manual': 'Enter path manually',
    'library.sourceType': 'Source type',
    'library.pathLabel': 'Path',
    'library.invalid.steam': 'Choose a readable Steam library containing the steamapps folder.',
    'library.invalid.folder': 'Choose a readable local folder.',
    'library.invalid.video': 'Choose readable MP4, M4V, MOV, MKV or WebM files.',
    'library.path': 'Absolute path or ~/…',
    'library.add': 'Add',
    'library.remove': 'Remove {path} from the library',
    'library.duplicate': 'Already in this list.',
    'library.tooLarge': 'The source list is too long. Add the folder containing the videos instead.',
    'library.unavailable': 'Unavailable',
    'library.chooseError': 'Could not open the file chooser. Enter a path manually or check the desktop portal. {error}',
    'setting.change-wallpaper-interval.name': 'Change Wallpaper Interval',
    'setting.change-wallpaper-interval.note': 'Minutes',
    'setting.change-wallpaper-mode.name': 'Change Wallpaper Mode',
    'setting.change-wallpaper.name': 'Change Wallpaper Automatically',
    'setting.wallpaper-transition.name': 'Wallpaper Transition',
    'setting.wallpaper-transition-duration.name': 'Transition Duration',
    'setting.wallpaper-transition-duration.note': 'Milliseconds',
    'setting.video-upscale.name': 'Video wallpapers',
    'setting.scene-video-upscale.name': 'Scene video textures',
    'setting.scene-image-upscale.name': 'Scene images',
    'setting.content-fit.name': 'Fit Mode',
    'setting.content-fit.note': 'Wallpaper scaling on the monitor',
    'setting.current-config-display-key.name': 'Configuring Display',
    'setting.current-config-display-key.note': 'Wallpaper selections apply to this display in per-monitor mode',
    'setting.debug-mode.name': 'Debug Mode',
    'setting.multi-display-mode.name': 'Display Mode',
    'setting.multi-display-mode.note': 'Clone renders once; per-monitor renders each display separately',
    'setting.mute.name': 'Mute Audio',
    'setting.application-rules.name': 'Application rules:',
    'setting.application-rules.note': 'Match desktop IDs, WM_CLASS values, executable names, or media player names',
    'setting.primary-display-key.name': 'Primary Display',
    'setting.primary-display-key.note': 'Clone mode renders this display first, then crops that image for the others',
    'setting.render-device.name': 'Rendering GPU',
    'setting.gfx-quality.name': 'Quality preset',
    'settingOption.gfx-quality.low': 'Low',
    'settingOption.gfx-quality.medium': 'Medium',
    'settingOption.gfx-quality.high': 'High',
    'settingOption.gfx-quality.ultra': 'Ultra',
    'settingOption.gfx-quality.custom': 'Custom',
    'setting.gfx-reflections.name': 'Reflections',
    'setting.gfx-volumetrics.name': 'Volumetric lighting',
    'settingOption.gfx-volumetrics.0': 'Disabled',
    'settingOption.gfx-volumetrics.1': 'Low',
    'settingOption.gfx-volumetrics.2': 'Medium',
    'settingOption.gfx-volumetrics.3': 'High',
    'settingOption.gfx-volumetrics.4': 'Ultra',
    'setting.gfx-shadows.name': 'Shadows',
    'settingOption.gfx-shadows.0': 'Disabled',
    'settingOption.gfx-shadows.1': 'Low',
    'settingOption.gfx-shadows.2': 'Medium',
    'settingOption.gfx-shadows.3': 'High',
    'settingOption.gfx-shadows.4': 'Ultra',
    'setting.gfx-postprocessing.name': 'Post-processing',
    'settingOption.gfx-postprocessing.0': 'Disabled',
    'settingOption.gfx-postprocessing.1': 'Enabled',
    'settingOption.gfx-postprocessing.2': 'Ultra',
    'settingOption.gfx-postprocessing.3': 'Ultra (Display HDR)',
    'setting.gfx-antialiasing.name': 'Anti-aliasing',
    'settingOption.gfx-antialiasing.0': 'None',
    'settingOption.gfx-antialiasing.1': 'MSAA x2',
    'settingOption.gfx-antialiasing.2': 'MSAA x4',
    'settingOption.gfx-antialiasing.3': 'MSAA x8',
    'setting.gfx-texture-resolution.name': 'Texture resolution',
    'settingOption.gfx-texture-resolution.0': 'High Quality',
    'settingOption.gfx-texture-resolution.1': 'High Performance',
    'settingOption.gfx-texture-resolution.2': 'Automatic',
    'setting.scene-fps.name': 'Frame Rate',
    'setting.scene-fps.note': 'Applies to scene, web, and video wallpapers',
    'setting.show-panel-menu.name': 'Show Panel Menu',
    'setting.startup-delay.name': 'Startup Delay',
    'setting.startup-delay.note': 'Milliseconds',
    'setting.playback-on-audio.name': 'Other application playing audio:',
    'setting.playback-on-battery.name': 'Laptop on battery:',
    'setting.playback-on-focus.name': 'Other application focused:',
    'setting.playback-on-maximize-or-fullscreen.name': 'Other application maximized or fullscreen:',
    'setting.volume.name': 'Volume Level',
    'settingOption.change-wallpaper-mode.0': 'Sequential',
    'settingOption.change-wallpaper-mode.1': 'Reverse',
    'settingOption.change-wallpaper-mode.2': 'Random',
    'settingOption.wallpaper-transition.0': 'Off',
    'settingOption.wallpaper-transition.1': 'Crossfade',
    'settingOption.wallpaper-transition.2': 'Slide left',
    'settingOption.wallpaper-transition.3': 'Slide right',
    'settingOption.wallpaper-transition.4': 'Slide up',
    'settingOption.wallpaper-transition.5': 'Slide down',
    'settingOption.wallpaper-transition.6': 'Circle out',
    'settingOption.wallpaper-transition.7': 'Circle in',
    'settingOption.wallpaper-transition.8': 'Diagonal wipe',
    'settingOption.wallpaper-transition.9': 'Random',
    'settingOption.content-fit.1': 'Cover',
    'settingOption.content-fit.2': 'Fill',
    'settingOption.content-fit.3': 'Stretch',
    'settingOption.multi-display-mode.clone': 'Clone single monitor',
    'settingOption.multi-display-mode.independent': 'Wallpaper per monitor',
    'settingOption.applicationRule.condition.0': 'Running',
    'settingOption.applicationRule.condition.1': 'Focused',
    'settingOption.applicationRule.condition.2': 'Maximized',
    'settingOption.applicationRule.condition.3': 'Fullscreen',
    'settingOption.applicationRule.condition.4': 'Playing audio',
    'settingOption.playback.0': 'Keep running',
    'settingOption.playback.1': 'Mute',
    'settingOption.playback.2': 'Pause per monitor',
    'settingOption.playback.3': 'Pause all',
    'settingOption.playback.4': 'Stop (free memory)',
    'settingOption.playback.pause': 'Pause',
    'settingOption.playback.stopMemory': 'Stop (free memory)',
    'settingOption.playback-on-audio.0': 'Keep running',
    'settingOption.playback-on-audio.1': 'Mute',
    'settingOption.playback-on-audio.3': 'Pause',
    'settingOption.playback-on-battery.0': 'Keep running',
    'settingOption.playback-on-battery.3': 'Pause',
    'settingOption.playback-on-battery.4': 'Stop (free memory)',
    'sort.name': 'Name',
    'sort.type': 'Type',
    'sort.updated': 'Updated',
    'status.applyingProperties': 'Applying wallpaper properties...',
    'status.connected': 'Connected',
    'status.connecting': 'Connecting to producer...',
    'status.disconnected': 'Disconnected',
    'status.loadedWallpapers': 'Loaded {count} wallpapers',
    'status.loadingWallpapers': 'Loading wallpapers...',
    'status.propertiesApplied': 'Wallpaper properties applied',
    'status.defaultsRestored': 'Defaults restored',
    'status.restoringDefaults': 'Restoring defaults...',
    'status.saved': 'Saved',
    'status.saving': 'Saving...',
    'status.selectingWallpaper': 'Selecting wallpaper...',
    'status.wallpaperSelected': 'Wallpaper selected',
    'status.wallpaperRemoved': 'Wallpaper removed',
    'status.removingWallpaper': 'Removing wallpaper...',
    'tab.browse': 'Browse',
    'tab.settings': 'Settings',
    'tag.unspecified': 'Unspecified',
    'theme.current': 'Theme: {theme}. Click to change.',
    'theme.dark': 'Dark',
    'theme.light': 'Light',
    'theme.system': 'System',
    'type.none': 'None',
    'type.scene': 'Scene',
    'type.unknown': 'unknown',
    'type.video': 'Video',
    'type.web': 'Web',
    'property.unsupported': 'Unsupported',
  },
  'zh-CN': {
    ...playlistStrings['zh-CN'],
    ...upscaleStrings['zh-CN'],
    ...workshopStrings['zh-CN'],
    'action.backToBrowse': '返回浏览',
    'action.changeWallpaper': '更换壁纸',
    'action.downloadScreenshot': '下载壁纸截图',
    'action.removeWallpaper': '移除壁纸',
    'action.chooseDisplay': '选择显示器',
    'action.close': '关闭',
    'action.cancel': '取消',
    'action.hideProperties': '隐藏属性',
    'action.openWallpaperSettings': '配置壁纸',
    'action.previewTransition': '预览壁纸切换动画',
    'action.refresh': '刷新',
    'action.addRule': '添加规则',
    'rule.condition': '应用程序条件',
    'rule.playback': '播放动作',
    'action.removeRule': '删除规则',
    'action.restoreDefaults': '恢复默认设置',
    'action.showProperties': '显示属性',
    'aria.browseWallpapers': '浏览壁纸',
    'aria.mainViews': '主视图',
    'aria.metadataFilters': '壁纸元数据筛选',
    'aria.producerSettings': 'Producer 设置',
    'aria.wallpaperFilters': '壁纸筛选',
    'aria.wallpaperGrid': '壁纸网格',
    'aria.wallpaperProperties': '壁纸属性',
    'count.wallpapers': '{count} 个壁纸',
    'confirm.restoreDefaults': '确定要恢复默认设置并清空播放列表、收藏和自定义标签吗？',
    'display.canvas': '显示器列表',
    'display.empty': 'producer 没有上报已连接显示器。',
    'display.menu': '显示器操作',
    'display.mode': '显示器模式',
    'display.muted': '已静音',
    'display.primary': '主显示器',
    'display.capturing': '正在截图…',
    'display.frameUnavailable': '这台显示器还没有可用画面，请等壁纸显示后重试。',
    'display.captureBusy': '另一张截图正在处理中，请稍后重试。',
    'display.captureFailed': '无法下载壁纸截图，请检查与 Vivid 的连接后重试。',
    'display.setPrimary': '设为主显示器',
    'display.subtitle': '更换壁纸会应用到高亮的显示器。',
    'display.title': '选择显示器',
    'display.toggleMute': '静音壁纸',
    'empty.noConfigurableProperties': '这张壁纸没有自带设置。',
    'empty.noMatches': '没有壁纸匹配当前筛选条件。',
    'empty.setLibrary': '请在设置的“壁纸库”中添加 Steam 库、本地文件夹或视频文件。',
    'empty.noProjects': '未找到壁纸，请检查设置中的壁纸来源并刷新。',
    'filter.contentRating': '内容分级',
    'filter.tags': '标签',
    'filter.type': '类型',
    'gpu.unavailable': 'Vivid 未找到可用的 Vulkan GPU。请检查显卡驱动和 /dev/dri 的访问权限。',
    'gpu.missingNvidiaExtension': '未找到可用的 Vulkan GPU。Flatpak 未加载与当前 NVIDIA 驱动匹配的扩展 {extension}。请在宿主机运行 flatpak update，然后重启 Vivid。',
    'inspector.noneSelected': '未选择壁纸',
    'inspector.wallpaper': '壁纸',
    'inspector.playback': '播放与显示',
    'inspector.properties': '壁纸自带设置',
    'inspector.inherit': '跟随全局',
    'inspector.mutedDisplay': '当前显示器已静音。',
    'settingOption.mute.true': '开启',
    'settingOption.mute.false': '关闭',
    'label.filter': '筛选',
    'label.language': '语言',
    'label.search': '搜索',
    'label.sort': '排序',
    'label.theme': '主题',
    'option.auto': '自动',
    'option.unavailable': '{value}（不可用）',
    'placeholder.search': '搜索壁纸、标签或项目名称',
    'project.subtitle': '{type} - {detail}',
    'project.untitled': '未命名',
    'rating.Everyone': '全年龄',
    'rating.Mature': '成人',
    'rating.Questionable': '敏感',
    'report.action': '报告问题',
    'report.wallpaper': '报告“{title}”的问题',
    'report.title': '报告壁纸问题',
    'report.subject': '标题',
    'report.defaultSubject': '[Vivid] {type}壁纸异常',
    'report.description': '问题描述',
    'report.placeholder': '请描述异常现象和复现步骤。例如，切换到这张壁纸后有声音，但画面一直是黑色。',
    'report.diagnostics': '诊断信息（可编辑）',
    'report.privacy': '请先检查草稿。GitHub Issue 提交后会公开，邮件将发给 {email}。',
    'report.copy': '复制报告',
    'report.copied': '报告已复制。',
    'report.manualCopy': '请手动复制下方已选中的内容。',
    'report.longMail': '正文较长，邮件只能预填标题。请先复制报告，再粘贴到邮件正文。',
    'report.longBoth': '正文较长，两个渠道都只能预填标题。请先复制报告，再粘贴到草稿中。',
    'report.mail': '写邮件',
    'report.github': '新建 GitHub Issue',
    'reset.defaultsDescription': '重置全局和壁纸设置，同时清空播放列表、收藏和自定义标签。',
    'section.library': '壁纸库与播放列表',
    'section.playback': '回放',
    'section.developer': '开发者',
    'section.experimental': '实验性',
    'section.general': '通用设置',
    'section.producerState': 'Producer 状态',
    'section.scene': '场景设置',
    'sceneAssets.help': '优先使用壁纸自带文件。其他纹理、字体、材质等统一从一个资源目录读取。留空时自动在 Steam 库查找 Wallpaper Engine 的 assets 目录。',
    'setting.scene-shader-source.name': '着色器来源',
    'settingOption.scene-shader-source.builtin': '内置',
    'settingOption.scene-shader-source.library': '资源库',
    'sceneAssets.directory': '资源目录',
    'sceneAssets.placeholder': '留空自动查找，或填写资源目录的绝对路径',
    'sceneAssets.choose': '选择目录',
    'sceneAssets.choosing': '选择中…',
    'sceneAssets.chooseError': '无法选择资源目录。请检查系统文件选择器是否可用，或手动输入可读路径。{error}',
    'sceneAssets.apply': '应用目录',
    'sceneAssets.auto': '恢复自动查找',
    'sceneAssets.detected': '已自动找到 {path}',
    'sceneAssets.selected': '正在使用 {path}',
    'sceneAssets.missing': '未找到外部资源目录。自带所需文件的壁纸仍可运行。',
    'sceneAssets.noLibrary': '已选择资源库着色器，但未找到资源目录。请设置 Steam 库或填写资源目录。',
    'error.title': '操作遇到问题',
    'error.settings': '打开场景设置',
    'error.directory': '请选择包含 materials、fonts 或 shaders 等子目录的资源目录。Flatpak 用户可点击“选择目录”授权访问。留空可恢复自动查找。',
    'error.builtin': '内置着色器加载失败。如果资源目录中有对应文件，可以切换到“资源库”。',
    'error.library': '请检查资源目录中是否有对应的着色器和依赖文件，也可以切换到“内置”。',
    'error.asset': '请检查壁纸文件和当前资源目录，确认下方文件存在且可读取。',
    'section.web': '网页设置',
    'library.title': '壁纸库',
    'library.addSource': '添加来源',
    'library.empty': '还没有添加壁纸来源',
    'library.emptyHint': '可以添加 Steam 库、本地文件夹或视频文件。',
    'library.steam': 'Steam 库',
    'library.steamHint': '读取创意工坊、默认壁纸和自制壁纸',
    'library.folder': '本地文件夹',
    'library.folderHint': '读取单个项目，或文件夹第一层的项目和视频',
    'library.video': '本地视频文件',
    'library.videoHint': '支持 MP4、M4V、MOV、MKV 和 WebM',
    'library.videoFolder': '本地视频 · {folder}',
    'library.manual': '手动输入路径',
    'library.sourceType': '来源类型',
    'library.pathLabel': '路径',
    'library.invalid.steam': '请选择包含 steamapps 文件夹且可读取的 Steam 库。',
    'library.invalid.folder': '请选择可读取的本地文件夹。',
    'library.invalid.video': '请选择可读取的 MP4、M4V、MOV、MKV 或 WebM 视频文件。',
    'library.path': '绝对路径或 ~/ 开头的路径',
    'library.add': '添加',
    'library.remove': '从壁纸库移除“{path}”',
    'library.duplicate': '该来源已在列表中。',
    'library.tooLarge': '来源列表过长，请改为添加视频所在的文件夹。',
    'library.unavailable': '暂时无法读取',
    'library.chooseError': '无法打开系统文件选择器，请手动输入路径或检查桌面门户。{error}',
    'setting.change-wallpaper-interval.name': '自动更换间隔',
    'setting.change-wallpaper-interval.note': '分钟',
    'setting.change-wallpaper-mode.name': '自动更换模式',
    'setting.change-wallpaper.name': '自动更换壁纸',
    'setting.wallpaper-transition.name': '壁纸切换动画',
    'setting.wallpaper-transition-duration.name': '动画时长',
    'setting.wallpaper-transition-duration.note': '毫秒',
    'setting.video-upscale.name': '视频壁纸',
    'setting.scene-video-upscale.name': '场景视频纹理',
    'setting.scene-image-upscale.name': '场景图片',
    'setting.content-fit.name': '适配模式',
    'setting.content-fit.note': '壁纸在显示器上的缩放方式',
    'setting.current-config-display-key.name': '当前配置的显示器',
    'setting.current-config-display-key.note': '每屏独立模式下，选择壁纸和属性会应用到这块显示器',
    'setting.debug-mode.name': '调试模式',
    'setting.multi-display-mode.name': '显示器模式',
    'setting.multi-display-mode.note': '复制模式只渲染一次；每屏模式为每块显示器单独渲染',
    'setting.mute.name': '静音',
    'setting.application-rules.name': '应用程序规则：',
    'setting.application-rules.note': '匹配桌面 ID、WM_CLASS、可执行文件名或媒体播放器名称',
    'setting.primary-display-key.name': '主显示器',
    'setting.primary-display-key.note': '复制模式先渲染这块屏，再把这个画面裁剪给其他屏',
    'setting.render-device.name': '渲染 GPU',
    'setting.gfx-quality.name': '质量预设',
    'settingOption.gfx-quality.low': '低',
    'settingOption.gfx-quality.medium': '中',
    'settingOption.gfx-quality.high': '高',
    'settingOption.gfx-quality.ultra': '超高',
    'settingOption.gfx-quality.custom': '自定义',
    'setting.gfx-reflections.name': '反射',
    'setting.gfx-volumetrics.name': '体积照明',
    'settingOption.gfx-volumetrics.0': '禁用',
    'settingOption.gfx-volumetrics.1': '低',
    'settingOption.gfx-volumetrics.2': '中',
    'settingOption.gfx-volumetrics.3': '高',
    'settingOption.gfx-volumetrics.4': '超高',
    'setting.gfx-shadows.name': '阴影',
    'settingOption.gfx-shadows.0': '禁用',
    'settingOption.gfx-shadows.1': '低',
    'settingOption.gfx-shadows.2': '中',
    'settingOption.gfx-shadows.3': '高',
    'settingOption.gfx-shadows.4': '超高',
    'setting.gfx-postprocessing.name': '后处理',
    'settingOption.gfx-postprocessing.0': '禁用',
    'settingOption.gfx-postprocessing.1': '启用',
    'settingOption.gfx-postprocessing.2': '超高',
    'settingOption.gfx-postprocessing.3': '超高（显示 HDR）',
    'setting.gfx-antialiasing.name': '抗锯齿',
    'settingOption.gfx-antialiasing.0': '无',
    'settingOption.gfx-antialiasing.1': 'MSAA x2',
    'settingOption.gfx-antialiasing.2': 'MSAA x4',
    'settingOption.gfx-antialiasing.3': 'MSAA x8',
    'setting.gfx-texture-resolution.name': '纹理分辨率',
    'settingOption.gfx-texture-resolution.0': '高质量',
    'settingOption.gfx-texture-resolution.1': '高性能',
    'settingOption.gfx-texture-resolution.2': '自动',
    'setting.scene-fps.name': '帧率',
    'setting.scene-fps.note': '作用于场景、网页和视频壁纸',
    'setting.show-panel-menu.name': '显示面板菜单',
    'setting.startup-delay.name': '启动延迟',
    'setting.startup-delay.note': '毫秒',
    'setting.playback-on-audio.name': '其他应用程序播放音频时：',
    'setting.playback-on-battery.name': '笔记本电脑使用电池时：',
    'setting.playback-on-focus.name': '其他应用程序成为焦点时：',
    'setting.playback-on-maximize-or-fullscreen.name': '其他应用程序最大化或全屏时：',
    'setting.volume.name': '音量',
    'settingOption.change-wallpaper-mode.0': '顺序',
    'settingOption.change-wallpaper-mode.1': '倒序',
    'settingOption.change-wallpaper-mode.2': '随机',
    'settingOption.wallpaper-transition.0': '关闭',
    'settingOption.wallpaper-transition.1': '淡入淡出',
    'settingOption.wallpaper-transition.2': '向左滑动',
    'settingOption.wallpaper-transition.3': '向右滑动',
    'settingOption.wallpaper-transition.4': '向上滑动',
    'settingOption.wallpaper-transition.5': '向下滑动',
    'settingOption.wallpaper-transition.6': '圆形扩散',
    'settingOption.wallpaper-transition.7': '圆形收拢',
    'settingOption.wallpaper-transition.8': '斜向擦除',
    'settingOption.wallpaper-transition.9': '随机',
    'settingOption.content-fit.1': '覆盖',
    'settingOption.content-fit.2': '填充',
    'settingOption.content-fit.3': '拉伸',
    'settingOption.multi-display-mode.clone': '复制单个显示器',
    'settingOption.multi-display-mode.independent': '每屏独立壁纸',
    'settingOption.applicationRule.condition.0': '运行中',
    'settingOption.applicationRule.condition.1': '成为焦点',
    'settingOption.applicationRule.condition.2': '最大化',
    'settingOption.applicationRule.condition.3': '全屏',
    'settingOption.applicationRule.condition.4': '播放音频',
    'settingOption.playback.0': '保持运行',
    'settingOption.playback.1': '静音',
    'settingOption.playback.2': '按显示器暂停',
    'settingOption.playback.3': '暂停所有',
    'settingOption.playback.4': '停止（释放内存）',
    'settingOption.playback.pause': '暂停',
    'settingOption.playback.stopMemory': '停止（释放内存）',
    'settingOption.playback-on-audio.0': '保持运行',
    'settingOption.playback-on-audio.1': '静音',
    'settingOption.playback-on-audio.3': '暂停',
    'settingOption.playback-on-battery.0': '保持运行',
    'settingOption.playback-on-battery.3': '暂停',
    'settingOption.playback-on-battery.4': '停止（释放内存）',
    'sort.name': '名称',
    'sort.type': '类型',
    'sort.updated': '更新时间',
    'status.applyingProperties': '正在应用壁纸属性...',
    'status.connected': '已连接',
    'status.connecting': '正在连接 producer...',
    'status.disconnected': '未连接',
    'status.loadedWallpapers': '已加载 {count} 个壁纸',
    'status.loadingWallpapers': '正在加载壁纸...',
    'status.propertiesApplied': '壁纸属性已应用',
    'status.defaultsRestored': '已恢复默认设置',
    'status.restoringDefaults': '正在恢复默认设置...',
    'status.saved': '已保存',
    'status.saving': '正在保存...',
    'status.selectingWallpaper': '正在选择壁纸...',
    'status.wallpaperSelected': '壁纸已选择',
    'status.wallpaperRemoved': '壁纸已移除',
    'status.removingWallpaper': '正在移除壁纸...',
    'tab.browse': '浏览',
    'tab.settings': '设置',
    'tag.unspecified': '未指定',
    'theme.current': '当前主题：{theme}。点击切换。',
    'theme.dark': '夜间',
    'theme.light': '日间',
    'theme.system': '跟随系统',
    'type.none': '无',
    'type.scene': '场景',
    'type.unknown': '未知',
    'type.video': '视频',
    'type.web': '网页',
    'property.unsupported': '不支持',
  },
};

function template(text, replacements = {}) {
  return `${text}`.replace(/\{(\w+)\}/g, (match, key) =>
    Object.prototype.hasOwnProperty.call(replacements, key) ? `${replacements[key]}` : match);
}

function t(key, replacements = {}) {
  const catalog = TRANSLATIONS[app.locale] ?? TRANSLATIONS.en;
  return template(catalog[key] ?? TRANSLATIONS.en[key] ?? key, replacements);
}

function tFallback(key, fallback, replacements = {}) {
  const catalog = TRANSLATIONS[app.locale] ?? TRANSLATIONS.en;
  const text = catalog[key] ?? TRANSLATIONS.en[key];
  return template(text ?? fallback, replacements);
}

function scheduleIdleWork(callback, timeout = projectRenderIdleTimeoutMs) {
  if ('requestIdleCallback' in window) {
    return {
      type: 'idle',
      id: window.requestIdleCallback(callback, {timeout}),
    };
  }

  return {
    type: 'timeout',
    id: window.setTimeout(() => callback({
      didTimeout: true,
      timeRemaining: () => 0,
    }), 16),
  };
}

function cancelIdleWork(handle) {
  if (!handle)
    return;
  if (handle.type === 'idle' && 'cancelIdleCallback' in window)
    window.cancelIdleCallback(handle.id);
  else
    window.clearTimeout(handle.id);
}

function logSlowWork(label, startedAt, details = {}) {
  const elapsedMs = performance.now() - startedAt;
  if (elapsedMs < slowWorkLogThresholdMs)
    return;
  console.info(`Vivid WebUI: ${label} took ${Math.round(elapsedMs)}ms`, details);
}

function normalizeLocale(value) {
  const normalized = `${value ?? ''}`.replace('_', '-').toLowerCase();
  if (normalized === 'zh' || normalized.startsWith('zh-'))
    return 'zh-CN';
  return 'en';
}

function detectInitialLocale() {
  const stored = window.localStorage.getItem(localeStorageKey);
  if (stored)
    return normalizeLocale(stored);
  for (const language of navigator.languages ?? [navigator.language]) {
    if (language)
      return normalizeLocale(language);
  }
  return 'en';
}

function normalizeThemeMode(value) {
  return ['system', 'light', 'dark'].includes(value) ? value : 'system';
}

function effectiveTheme(mode = app.themeMode) {
  const normalized = normalizeThemeMode(mode);
  if (normalized === 'dark')
    return 'dark';
  if (normalized === 'light')
    return 'light';
  return systemThemeQuery.matches ? 'dark' : 'light';
}

function detectInitialThemeMode() {
  return normalizeThemeMode(window.localStorage.getItem(themeStorageKey));
}

const themeIcons = {
  system: `
    <svg class="icon" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M12 2v2"></path>
      <path d="M14.837 16.385a6 6 0 1 1-7.223-7.222c.624-.147.97.66.715 1.248a4 4 0 0 0 5.26 5.259c.589-.255 1.396.09 1.248.715"></path>
      <path d="M16 12a4 4 0 0 0-4-4"></path>
      <path d="m19 5-1.256 1.256"></path>
      <path d="M20 12h2"></path>
    </svg>
  `,
  light: `
    <svg class="icon" viewBox="0 0 24 24" aria-hidden="true">
      <circle cx="12" cy="12" r="4"></circle>
      <path d="M12 2v2"></path>
      <path d="M12 20v2"></path>
      <path d="m4.93 4.93 1.41 1.41"></path>
      <path d="m17.66 17.66 1.41 1.41"></path>
      <path d="M2 12h2"></path>
      <path d="M20 12h2"></path>
      <path d="m6.34 17.66-1.41 1.41"></path>
      <path d="m19.07 4.93-1.41 1.41"></path>
    </svg>
  `,
  dark: `
    <svg class="icon" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M20.99 13.1A8.5 8.5 0 1 1 10.9 3.01 6.5 6.5 0 0 0 20.99 13.1Z"></path>
    </svg>
  `,
};

function renderThemeButton() {
  if (!dom.themeButton)
    return;
  const mode = normalizeThemeMode(app.themeMode);
  dom.themeButton.innerHTML = themeIcons[mode];
  const title = t('theme.current', {theme: t(`theme.${mode}`)});
  dom.themeButton.title = title;
  dom.themeButton.setAttribute('aria-label', title);
  dom.themeButton.dataset.themeMode = mode;
}

function applyThemeMode(mode, {persist = true} = {}) {
  app.themeMode = normalizeThemeMode(mode);
  const theme = effectiveTheme(app.themeMode);
  document.documentElement.dataset.themeMode = app.themeMode;
  document.documentElement.dataset.theme = theme;
  if (persist)
    window.localStorage.setItem(themeStorageKey, app.themeMode);
  renderThemeButton();
}

function cycleThemeMode() {
  const modes = ['system', 'light', 'dark'];
  const currentIndex = modes.indexOf(normalizeThemeMode(app.themeMode));
  applyThemeMode(modes[(currentIndex + 1) % modes.length]);
}

function localizeStaticDocument() {
  document.documentElement.lang = app.locale;
  document.title = 'Vivid Wallpaper';
  document.querySelectorAll('[data-i18n]').forEach(element => {
    if (element === dom.statusText)
      return;
    element.textContent = t(element.dataset.i18n);
  });
  document.querySelectorAll('[data-i18n-title]').forEach(element => {
    element.title = t(element.dataset.i18nTitle);
  });
  document.querySelectorAll('[data-i18n-aria-label]').forEach(element => {
    element.setAttribute('aria-label', t(element.dataset.i18nAriaLabel));
  });
  document.querySelectorAll('[data-i18n-placeholder]').forEach(element => {
    element.setAttribute('placeholder', t(element.dataset.i18nPlaceholder));
  });
}

function issueKey(message) {
  // The controller prefixes an error code on a failed write. The same
  // renderer diagnostic can arrive again through the status snapshot.
  return String(message).replace(/^[A-Z_]+:\s*/, '');
}

function rendererErrorTarget(message, targets) {
  const route = message.match(/^renderer route (\d+)\b/)?.[1];
  return targets?.[route];
}

function sameWallpaper(left, right) {
  return left?.projectPath === right?.projectPath && left?.displayKey === right?.displayKey;
}

function showIssue(message, target = null) {
  const key = issueKey(message);
  if (!key || /^CONTROL_SUPERSEDED:/.test(message))
    return;
  if (!dom.errorDialog.open) {
    app.errorReports = [];
    dom.errorReports.replaceChildren();
  }
  // A single dialog can contain failures from multiple displays. Keep each
  // report scoped to one wallpaper and its own per-display settings.
  if (target?.projectPath) {
    let report = app.errorReports.find(item => sameWallpaper(item, target));
    if (!report) {
      report = {...target, errors: new Set()};
      app.errorReports.push(report);
      renderErrorReports();
    }
    report.errors.add(key);
  }
  if (dom.errorDialog.open && dom.errorDetails.textContent.split('\n\n').some(item => issueKey(item) === key))
    return;
  let hint = '';
  if (/unresolved built-in scene shaders/i.test(key))
    hint = 'error.builtin';
  else if (/unresolved library scene shaders|\/shaders\/|\/[^ ]+\.(?:frag|vert|geom)\b/i.test(key))
    hint = 'error.library';
  else if (/assets directory/i.test(key))
    hint = 'error.directory';
  else if (/\/assets\/|missing file|invalid file|font|texture/i.test(key))
    hint = 'error.asset';
  if (hint || !dom.errorDialog.open) {
    dom.errorHint.hidden = !hint;
    dom.errorHint.textContent = hint ? t(hint) : '';
    dom.errorSettings.hidden = !hint && key !== t('sceneAssets.noLibrary');
  }
  dom.errorDetails.textContent = dom.errorDialog.open
    ? dom.errorDetails.textContent + '\n\n' + message
    : message;
  if (!dom.errorDialog.open)
    dom.errorDialog.showModal();
}

function reportRendererErrors(selection, errors = [], targets = {}) {
  // A snapshot requested before or during a wallpaper change may still
  // describe the outgoing renderer, even after the new first frame arrives.
  if (selection !== app.selectionRequest)
    return;
  const active = new Map();
  for (const error of errors.map(issueKey)) {
    const previous = app.rendererErrors.get(error);
    const target = rendererErrorTarget(error, targets) ?? previous;
    if (!app.rendererErrors.has(error) || !sameWallpaper(previous, target))
      setStatus(error, 'error', target);
    active.set(error, target);
  }
  app.rendererErrors = active;
}

async function checkRendererStatus() {
  const selection = app.settledSelectionRequest;
  if (document.hidden || dom.reportDialog.open || app.statusRequestPending || selection !== app.selectionRequest)
    return;
  app.statusRequestPending = true;
  try {
    const response = await requestJson('/api/renderer-status');
    reportRendererErrors(selection, response.errors, response.errorTargets);
    if (selection === app.selectionRequest) {
      app.state['renderer-upscaling'] = response.upscaling ?? {};
      updateUpscaleStatus();
      if (response.playlist)
        await syncPlaylistStatus(response.playlist, selection);
    }
    app.statusError = '';
  } catch (error) {
    if (selection !== app.selectionRequest)
      return;
    if (app.statusError !== error.message)
      setStatus(error.message, 'error');
    app.statusError = error.message;
  } finally {
    app.statusRequestPending = false;
  }
}

function setStatus(text, state = 'neutral', target = null) {
  if (state === 'error') {
    if (/^CONTROL_SUPERSEDED:/.test(text))
      return;
    const key = issueKey(text);
    if (!app.rendererErrors.has(key) || !sameWallpaper(app.rendererErrors.get(key), target))
      showIssue(text, target);
    if (key.startsWith('renderer route '))
      app.rendererErrors.set(key, target);
  }
  app.statusLocalization = null;
  dom.statusText.title = text;
  dom.statusText.dataset.state = state;
}

function setLocalizedStatus(key, state = 'neutral', replacements = {}) {
  app.statusLocalization = {key, state, replacements};
  const text = t(key, replacements);
  dom.statusText.title = text;
  dom.statusText.dataset.state = state;
}

function updateReportDraft() {
  const draft = reportDraft(dom.reportSubject.value, dom.reportDescription.value, dom.reportDiagnostics.value);
  dom.reportGithub.href = draft.github;
  dom.reportMail.href = draft.mail;
  dom.reportLength.hidden = draft.mail.includes('&body=');
  dom.reportLength.textContent = t(draft.github.includes('&body=') ? 'report.longMail' : 'report.longBoth');
  dom.reportStatus.textContent = '';
  dom.reportManualCopy.hidden = true;
  dom.reportCopy.disabled = !draft.body;
  return draft;
}

async function copyReport() {
  const {body} = updateReportDraft();
  try {
    await navigator.clipboard.writeText(body);
    dom.reportStatus.textContent = t('report.copied');
  } catch (error) {
    dom.reportStatus.textContent = t('report.manualCopy');
    dom.reportManualCopy.value = body;
    dom.reportManualCopy.hidden = false;
    dom.reportManualCopy.focus();
    dom.reportManualCopy.select();
  }
}

function openWallpaperReport(project, target = null) {
  // Reporting from a card must not load the wallpaper or change the display.
  // Prefer the current output when the project is playing on several screens.
  const current = wallpaperTargetDisplayKey();
  let displayKey = target?.displayKey || current;
  if (!target && multiDisplayMode() === 'independent' && activeProjectPath() !== project.path) {
    const playing = sortedLiveOutputs().find(output =>
      projectPathFromOutputEntry(perOutputEntryByKey(outputDisplayKey(output))) === project.path);
    displayKey = outputDisplayKey(playing) || current;
  }
  const errors = new Set(target?.errors);
  for (const [message, source] of app.rendererErrors) {
    if (source?.projectPath === project.path && source.displayKey === displayKey)
      errors.add(message);
  }
  const id = workshopId(project);
  dom.reportProject.textContent = project.title || project.basename || formatPathName(project.path);
  dom.reportSubject.value = t('report.defaultSubject', {type: formatType(project.type)}) +
    (id ? ` · Workshop ${id}` : '');
  dom.reportDescription.value = '';
  dom.reportDiagnostics.value = wallpaperDiagnostics({
    project, displayKey, state: app.state, environment: app.environment, errors: [...errors],
  });
  dom.reportPrivacy.textContent = t('report.privacy', {email: reportEmail});
  updateReportDraft();
  dom.reportDialog.showModal();
}

function renderErrorReports() {
  dom.errorReports.replaceChildren();
  for (const target of app.errorReports) {
    // The initial renderer snapshot can arrive before the library is loaded.
    const entry = perOutputEntryByKey(target.displayKey);
    const project = projectByPath(target.projectPath) ?? {
      path: target.projectPath, type: entry['project-type'] ?? entry.projectType,
      title: formatPathName(target.projectPath),
    };
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'secondary-button';
    button.title = t('report.wallpaper', {title: project.title});
    button.textContent = app.errorReports.length === 1 ? t('report.action') : button.title;
    button.addEventListener('click', () => openWallpaperReport(project, target));
    dom.errorReports.append(button);
  }
}

function clearReportDraft() {
  dom.reportSubject.value = '';
  dom.reportDescription.value = '';
  dom.reportDiagnostics.value = '';
  dom.reportManualCopy.value = '';
  dom.reportGithub.removeAttribute('href');
  dom.reportMail.removeAttribute('href');
}

/*
 * Official Wallpaper Engine 2.8.42 `getQualityPreset()` writes this gfx bundle
 * plus fps, texture resolution ("full" on every tier), and a `preset` name.
 * Official presets always write resolution: "full", so applying Low/Medium/High/Ultra
 * resets Texture resolution to High Quality (`gfx-texture-resolution` 0). Frame Rate
 * stays an independent knob; Quality does not write `scene-fps`.
 * The dropdown is derived from those existing keys; nothing persists `gfx-quality`.
 */
const GFX_QUALITY_PRESET_ORDER = ['low', 'medium', 'high', 'ultra'];
const GFX_QUALITY_PRESET_LABELS = {
  low: 'Low',
  medium: 'Medium',
  high: 'High',
  ultra: 'Ultra',
  custom: 'Custom',
};
const GFX_QUALITY_BUNDLE_KEYS = [
  'gfx-reflections',
  'gfx-volumetrics',
  'gfx-shadows',
  'gfx-postprocessing',
  'gfx-antialiasing',
  'gfx-texture-resolution',
];
const GFX_QUALITY_PRESETS = {
  low: {
    'gfx-reflections': false,
    'gfx-volumetrics': 1,
    'gfx-shadows': 1,
    'gfx-postprocessing': 0,
    'gfx-antialiasing': 0,
    'gfx-texture-resolution': 0,
  },
  medium: {
    'gfx-reflections': true,
    'gfx-volumetrics': 2,
    'gfx-shadows': 2,
    'gfx-postprocessing': 1,
    'gfx-antialiasing': 0,
    'gfx-texture-resolution': 0,
  },
  high: {
    'gfx-reflections': true,
    'gfx-volumetrics': 3,
    'gfx-shadows': 3,
    'gfx-postprocessing': 1,
    'gfx-antialiasing': 1,
    'gfx-texture-resolution': 0,
  },
  ultra: {
    'gfx-reflections': true,
    'gfx-volumetrics': 4,
    'gfx-shadows': 4,
    'gfx-postprocessing': 2,
    'gfx-antialiasing': 1,
    'gfx-texture-resolution': 0,
  },
};

function gfxQualityInt(value, fallback) {
  const parsed = Number.parseInt(`${value ?? ''}`, 10);
  return Number.isFinite(parsed) ? parsed : fallback;
}

function gfxQualityBundleFromGlobal(global = app.global) {
  return {
    'gfx-reflections': Boolean(global?.['gfx-reflections']),
    'gfx-volumetrics': gfxQualityInt(global?.['gfx-volumetrics'], 2),
    'gfx-shadows': gfxQualityInt(global?.['gfx-shadows'], 2),
    'gfx-postprocessing': gfxQualityInt(global?.['gfx-postprocessing'], 1),
    'gfx-antialiasing': gfxQualityInt(global?.['gfx-antialiasing'], 1),
    'gfx-texture-resolution': gfxQualityInt(global?.['gfx-texture-resolution'], 0),
  };
}

function gfxQualityBundlesEqual(left, right) {
  return GFX_QUALITY_BUNDLE_KEYS.every(key => left[key] === right[key]);
}

function detectGfxQuality(global = app.global) {
  const current = gfxQualityBundleFromGlobal(global);
  for (const name of GFX_QUALITY_PRESET_ORDER) {
    if (gfxQualityBundlesEqual(current, GFX_QUALITY_PRESETS[name]))
      return name;
  }
  return 'custom';
}

function gfxQualitySelectOptions() {
  const options = GFX_QUALITY_PRESET_ORDER.map(name => [
    name,
    tFallback(`settingOption.gfx-quality.${name}`, GFX_QUALITY_PRESET_LABELS[name]),
  ]);
  if (detectGfxQuality() === 'custom') {
    options.push([
      'custom',
      tFallback('settingOption.gfx-quality.custom', GFX_QUALITY_PRESET_LABELS.custom),
    ]);
  }
  return options;
}

function syncGfxQualityControl() {
  const definition = SETTINGS.find(item => item.key === 'gfx-quality');
  if (!definition)
    return;
  applySettingControlValue(definition, detectGfxQuality());
}

function applyGfxQualityPreset(name) {
  const bundle = GFX_QUALITY_PRESETS[name];
  if (!bundle)
    return;
  if (gfxQualityBundlesEqual(gfxQualityBundleFromGlobal(), bundle)) {
    syncGfxQualityControl();
    return;
  }

  app.populatingSettings = true;
  Object.assign(app.global, bundle);
  for (const key of GFX_QUALITY_BUNDLE_KEYS) {
    const definition = SETTINGS.find(item => item.key === key);
    if (definition)
      applySettingControlValue(definition, bundle[key]);
  }
  syncGfxQualityControl();
  app.populatingSettings = false;
  sendConfigPatch(bundle);
}

const UPSCALE_SETTINGS = [
  {key: 'video-upscale', name: 'Video wallpapers'},
  {key: 'scene-video-upscale', name: 'Scene video textures'},
  {key: 'scene-image-upscale', name: 'Scene images', experimental: true},
].map(setting => ({
  ...setting, section: 'playback', type: 'upscale', defaultValue: 0,
  afterSave() {
    renderPlaybackControls();
    window.setTimeout(checkRendererStatus, 350);
  },
}));

const SETTINGS = [
  {
    section: 'general',
    key: 'content-fit',
    name: 'Fit Mode',
    note: 'Wallpaper scaling on the monitor',
    afterSave: renderPlaybackControls,
    type: 'select',
    valueType: 'integer',
    options: [
      ['1', 'Cover'],
      ['2', 'Fill'],
      ['3', 'Stretch'],
    ],
  },
  {
    section: 'general',
    key: 'multi-display-mode',
    name: 'Display Mode',
    note: 'Clone renders once; per-monitor renders each display separately',
    type: 'select',
    options: [
      ['clone', 'Clone single monitor'],
      ['independent', 'Wallpaper per monitor'],
    ],
    afterSave: () => refreshState(),
  },
  {
    section: 'general',
    key: 'current-config-display-key',
    name: 'Configuring Display',
    note: 'Wallpaper selections apply to this display in per-monitor mode',
    type: 'select',
    dynamicOptions: configuringDisplayOptions,
    afterSave: syncSelectedProjectFromState,
  },
  {
    section: 'general',
    key: 'primary-display-key',
    name: 'Primary Display',
    note: 'Clone mode renders this display first, then crops that image for the others',
    type: 'select',
    dynamicOptions: primaryDisplayOptions,
    afterSave: () => refreshState(),
  },
  {section: 'general', key: 'mute', name: 'Mute Audio', type: 'boolean', afterSave: renderPlaybackControls,
    options: [['false', 'Off'], ['true', 'On']]},
  {section: 'general', key: 'volume', name: 'Volume Level', type: 'range', min: 0, max: 100, step: 1,
    afterSave: renderPlaybackControls},
  {section: 'general', key: 'show-panel-menu', name: 'Show Panel Menu', type: 'boolean'},
  {
    section: 'general',
    key: 'wallpaper-transition',
    name: 'Wallpaper Transition',
    type: 'select',
    valueType: 'integer',
    defaultValue: 1,
    options: [
      ['0', 'Off'],
      ['1', 'Crossfade'],
      ['2', 'Slide left'],
      ['3', 'Slide right'],
      ['4', 'Slide up'],
      ['5', 'Slide down'],
      ['6', 'Circle out'],
      ['7', 'Circle in'],
      ['8', 'Diagonal wipe'],
      ['9', 'Random'],
    ],
  },
  {
    section: 'general',
    key: 'wallpaper-transition-duration',
    name: 'Transition Duration',
    note: 'Milliseconds',
    type: 'range',
    min: 100,
    max: 3000,
    step: 50,
    defaultValue: 600,
    debounce: 150,
  },
  {section: 'playlist', key: 'change-wallpaper', name: 'Change Wallpaper Automatically', type: 'boolean',
    afterSave: playlistSettingsChanged},
  {
    section: 'playlist',
    key: 'change-wallpaper-mode',
    name: 'Change Wallpaper Mode',
    type: 'select',
    valueType: 'integer',
    options: [
      ['0', 'Sequential'],
      ['1', 'Reverse'],
      ['2', 'Random'],
    ],
  },
  {
    section: 'playlist',
    key: 'change-wallpaper-interval',
    name: 'Change Wallpaper Interval',
    note: 'Minutes',
    type: 'number',
    min: 1,
    max: 1440,
    step: 1,
    debounce: 350,
  },
  {
    /*
     * The persisted key remains scene-fps for compatibility with existing
     * producer configs and socket payloads. It is shown under General because
     * the producer applies this rate to scene, web, and video render paths.
     */
    section: 'general',
    key: 'scene-fps',
    name: 'Frame Rate',
    note: 'Applies to scene, web, and video wallpapers',
    type: 'number',
    min: 5,
    max: 240,
    step: 1,
    debounce: 250,
  },
  {
    section: 'scene',
    key: 'gfx-quality',
    name: 'Quality preset',
    type: 'select',
    persist: false,
    currentValue: detectGfxQuality,
    applyLocal: applyGfxQualityPreset,
    dynamicOptions: gfxQualitySelectOptions,
  },
  {
    section: 'scene',
    key: 'gfx-reflections',
    name: 'Reflections',
    type: 'boolean',
    defaultValue: true,
  },
  {
    section: 'scene',
    key: 'gfx-volumetrics',
    name: 'Volumetric lighting',
    type: 'select',
    valueType: 'integer',
    defaultValue: 2,
    options: [
      ['0', 'Disabled'],
      ['1', 'Low'],
      ['2', 'Medium'],
      ['3', 'High'],
      ['4', 'Ultra'],
    ],
  },
  {
    section: 'scene',
    key: 'gfx-shadows',
    name: 'Shadows',
    type: 'select',
    valueType: 'integer',
    defaultValue: 2,
    options: [
      ['0', 'Disabled'],
      ['1', 'Low'],
      ['2', 'Medium'],
      ['3', 'High'],
      ['4', 'Ultra'],
    ],
  },
  {
    section: 'scene',
    key: 'gfx-postprocessing',
    name: 'Post-processing',
    type: 'select',
    valueType: 'integer',
    defaultValue: 1,
    options: [
      ['0', 'Disabled'],
      ['1', 'Enabled'],
      ['2', 'Ultra'],
      ['3', 'Ultra (Display HDR)'],
    ],
  },
  {
    section: 'scene',
    key: 'gfx-antialiasing',
    name: 'Anti-aliasing',
    type: 'select',
    valueType: 'integer',
    defaultValue: 1,
    options: [
      ['0', 'None'],
      ['1', 'MSAA x2'],
      ['2', 'MSAA x4'],
      ['3', 'MSAA x8'],
    ],
  },
  {
    section: 'scene',
    key: 'gfx-texture-resolution',
    name: 'Texture resolution',
    type: 'select',
    valueType: 'integer',
    defaultValue: 0,
    options: [
      ['0', 'High Quality'],
      ['1', 'High Performance'],
      ['2', 'Automatic'],
    ],
  },
  {
    section: 'scene',
    key: 'scene-shader-source',
    name: 'Shader source',
    type: 'select',
    defaultValue: 'builtin',
    options: [
      ['builtin', 'Built-in'],
      ['library', 'Resource library'],
    ],
  },
  ...UPSCALE_SETTINGS,
  {
    section: 'playback',
    key: 'playback-on-focus',
    name: 'Other application focused:',
    type: 'select',
    valueType: 'integer',
    optionKey: 'playback',
    options: [
      ['0', 'Keep running'],
      ['1', 'Mute'],
      ['2', 'Pause per monitor'],
      ['3', 'Pause all'],
    ],
  },
  {
    section: 'playback',
    key: 'playback-on-maximize-or-fullscreen',
    name: 'Other application maximized or fullscreen:',
    type: 'select',
    valueType: 'integer',
    optionKey: 'playback',
    options: [
      ['0', 'Keep running'],
      ['1', 'Mute'],
      ['2', 'Pause per monitor'],
      ['3', 'Pause all'],
      ['4', 'Stop (free memory)'],
    ],
  },
  {
    section: 'playback',
    key: 'playback-on-audio',
    name: 'Other application playing audio:',
    type: 'select',
    valueType: 'integer',
    options: [
      ['0', 'Keep running'],
      ['1', 'Mute'],
      ['3', 'Pause'],
    ],
  },
  {
    section: 'playback',
    key: 'playback-on-battery',
    name: 'Laptop on battery:',
    type: 'select',
    valueType: 'integer',
    options: [
      ['0', 'Keep running'],
      ['3', 'Pause'],
      ['4', 'Stop (free memory)'],
    ],
  },
  {
    section: 'playback',
    key: 'application-rules',
    name: 'Application rules:',
    note: 'Match desktop IDs, WM_CLASS values, executable names, or media player names',
    type: 'rules',
    debounce: 500,
  },
  {
    section: 'general',
    key: 'render-device',
    name: 'Rendering GPU',
    type: 'select',
    dynamicOptions: gpuDeviceOptions,
    afterSave: () => refreshState(),
  },
  {section: 'developer', key: 'debug-mode', name: 'Debug Mode', type: 'boolean'},
  {
    section: 'developer',
    key: 'startup-delay',
    name: 'Startup Delay',
    note: 'Milliseconds',
    type: 'number',
    min: 0,
    max: 10000,
    step: 100,
    debounce: 350,
  },
];

const PLAYBACK_SETTINGS = SETTINGS.filter(({key}) => ['content-fit', 'mute', 'volume'].includes(key));
const displaySettingsHiddenFromSettingsPage = new Set([
  'multi-display-mode',
  'current-config-display-key',
  'primary-display-key',
]);

const browserSortKeys = new Set(['name', 'updated-time', 'type']);
const contentRatings = ['Everyone', 'Questionable', 'Mature'];

const allowedMarkupTags = new Set([
  'a',
  'b',
  'big',
  'blockquote',
  'br',
  'center',
  'code',
  'div',
  'em',
  'font',
  'hr',
  'i',
  'img',
  'li',
  'ol',
  'p',
  'small',
  'span',
  'strong',
  'sub',
  'sup',
  'u',
  'ul',
]);

const dropMarkupTags = new Set([
  'script',
  'style',
  'iframe',
  'object',
  'embed',
  'canvas',
  'svg',
  'math',
  'link',
  'meta',
]);

const allowedMarkupAttributes = {
  a: new Set(['href', 'title']),
  font: new Set(['color', 'face', 'size']),
  img: new Set(['alt', 'src', 'title']),
};

async function requestJson(path, options = {}) {
  const response = await fetch(path, {
    cache: 'no-store',
    ...options,
    headers: {
      'Content-Type': 'application/json',
      ...(options.headers ?? {}),
    },
  });
  const payload = await response.json();
  if (!response.ok || !payload.ok) {
    const error = new Error(payload.error ?? `HTTP ${response.status}`);
    error.status = response.status;
    if (options.method === 'POST' && error.message.startsWith('CONTROL_RENDERER_START_FAILED:')) {
      // SET_STATE waits for every output. The first worker to fail may not
      // belong to the display that initiated the change. Only use the route
      // if the diagnostic is still present in the matching status snapshot.
      const key = issueKey(error.message);
      const status = await requestJson('/api/renderer-status').catch(() => null);
      if (status?.errors?.includes(key))
        error.target = rendererErrorTarget(key, status.errorTargets);
    }
    throw error;
  }
  return payload;
}

function controlPayload(response) {
  return response?.control?.payload ?? response?.state ?? {};
}

function renderGpuWarning() {
  const devices = app.state?.['gpu-devices'];
  const extension = app.state?.['missing-nvidia-extension'];
  dom.gpuWarning.hidden = !Array.isArray(devices) || devices.length > 0;
  if (!dom.gpuWarning.hidden) {
    dom.gpuWarning.textContent = extension
      ? t('gpu.missingNvidiaExtension', {extension})
      : t('gpu.unavailable');
  }
}

function gpuDeviceSelector(device) {
  return device?.selector ?? device?.['render-node'] ?? device?.renderNode ?? device?.render_node ?? '';
}

function gpuDeviceOptions(currentValue) {
  const options = [['auto', t('option.auto')]];
  for (const device of app.state?.['gpu-devices'] ?? []) {
    const selector = gpuDeviceSelector(device);
    if (!selector)
      continue;
    // A verified node can appear after the user saved a UUID. Show the
    // current node but keep the selected value tied to that same GPU.
    const savedUuid = device.uuid && device.uuid !== '0'.repeat(32) &&
      currentValue === `uuid:${device.uuid}`;
    const name = device?.name ?? selector;
    options.push([savedUuid ? currentValue : selector, `${selector} : ${name}`]);
  }
  return options;
}

function outputConsumerId(output) {
  const value = Number(output?.consumerOutputId ?? output?.consumer_output_id ?? 0);
  return Number.isFinite(value) && value > 0 ? value : 0;
}

function outputDisplayKey(output) {
  const value = `${output?.displayKey ?? output?.display_key ?? ''}`.trim();
  return value;
}

function outputDisplayLabel(output) {
  const id = outputConsumerId(output);
  const name = `${output?.displayName ?? ''}`.trim();
  const desktop = `${output?.desktop ?? ''}`.trim();
  const monitorIndex = Number(output?.monitorIndex ?? 0);
  const width = Number(output?.physicalWidth ?? output?.routeWidth ?? output?.logicalWidth ?? 0);
  const height = Number(output?.physicalHeight ?? output?.routeHeight ?? output?.logicalHeight ?? 0);
  const title = name || desktop || `Monitor ${monitorIndex}`;
  const size = width > 0 && height > 0 ? ` ${width}x${height}` : '';
  return `${title}${size} (#${id})`;
}

function liveOutputOptions() {
  const seen = new Set();
  const options = [];
  for (const output of sortedLiveOutputs()) {
    const key = outputDisplayKey(output);
    if (!key || seen.has(key))
      continue;
    seen.add(key);
    options.push([key, outputDisplayLabel(output)]);
  }
  return options;
}

function configuringDisplayOptions() {
  return liveOutputOptions();
}

function primaryDisplayOptions() {
  return [['', t('option.auto')], ...liveOutputOptions()];
}

function settingName(definition) {
  return tFallback(`setting.${definition.key}.name`, definition.name);
}

function settingNote(definition) {
  if (!definition.note)
    return '';
  return tFallback(`setting.${definition.key}.note`, definition.note);
}

function settingOptionText(definition, value, fallback) {
  return tFallback(`settingOption.${definition.optionKey ?? definition.key}.${value}`, fallback);
}

function settingOptions(definition, currentValue = '') {
  const normalizedValue = `${currentValue ?? ''}`;
  const options = definition.dynamicOptions
    ? definition.dynamicOptions(normalizedValue)
    : (definition.options ?? []).map(([value, text]) => [
        value,
        settingOptionText(definition, value, text),
      ]);
  if (!normalizedValue || options.some(([value]) => value === normalizedValue))
    return options;
  return [...options, [normalizedValue, t('option.unavailable', {value: normalizedValue})]];
}

function rebuildSelectOptions(definition, control, currentValue = '') {
  const options = settingOptions(definition, currentValue);
  control.replaceChildren(...options.map(([value, text]) => new Option(text, value)));
  setSelectValue(control, currentValue);
}

function isStateOutputVisible() {
  return Boolean(dom.stateOutput && dom.stateDetails?.open);
}

function renderStateOutputNow() {
  if (!dom.stateOutput)
    return;
  const startedAt = performance.now();
  dom.stateOutput.textContent = JSON.stringify(app.state ?? {}, null, 2);
  app.stateOutputDirty = false;
  logSlowWork('state JSON render', startedAt);
}

function scheduleStateOutputRender() {
  if (!isStateOutputVisible() || app.stateOutputRenderHandle)
    return;
  app.stateOutputRenderHandle = scheduleIdleWork(() => {
    app.stateOutputRenderHandle = null;
    if (app.stateOutputDirty && isStateOutputVisible())
      renderStateOutputNow();
  }, 120);
}

function updateStateOutput() {
  renderGpuWarning();
  /*
   * The producer state can grow with per-wallpaper property payloads. Keep the
   * developer JSON accurate without serializing and painting a large hidden
   * <pre> on every startup, project refresh, or property edit.
   */
  app.stateOutputDirty = true;
  scheduleStateOutputRender();
}

function parseJsonObject(value) {
  if (!value)
    return {};
  if (typeof value === 'object' && !Array.isArray(value))
    return value;
  if (typeof value !== 'string')
    return {};
  try {
    const parsed = JSON.parse(value);
    return parsed && typeof parsed === 'object' && !Array.isArray(parsed) ? parsed : {};
  } catch (_error) {
    return {};
  }
}

function formatType(type) {
  const normalized = type ? `${type}` : '';
  return normalized
    ? tFallback(`type.${normalized}`, normalized)
    : t('type.unknown');
}

function formatContentRating(rating) {
  const normalized = rating ? `${rating}` : 'Everyone';
  return tFallback(`rating.${normalized}`, normalized);
}

function formatFilterValue(group, value) {
  if (group === 'contentrating')
    return formatContentRating(value);
  if (group === 'tags' && value === 'Unspecified')
    return t('tag.unspecified');
  return value;
}

function formatWallpaperCount(count) {
  return t('count.wallpapers', {
    count,
    plural: count === 1 ? '' : 's',
  });
}

function formatProjectDetail(project) {
  if (project.customTags?.length)
    return project.customTags.join(', ');
  if (project.tags?.[0])
    return project.tags[0];
  if (project.contentrating)
    return formatContentRating(project.contentrating);
  return formatPathName(project.path);
}

function stripMarkup(text, fallback = '') {
  const source = typeof text === 'string' && text.trim() ? text : fallback;
  const template = document.createElement('template');
  template.innerHTML = source;
  return (template.content.textContent || source || fallback).trim();
}

function isSafeLinkUrl(value) {
  if (!value)
    return false;
  try {
    const url = new URL(value, window.location.href);
    return ['http:', 'https:', 'steam:'].includes(url.protocol);
  } catch (_error) {
    return false;
  }
}

function isRemoteImageUrl(value) {
  if (!value)
    return false;
  try {
    const url = new URL(value, window.location.href);
    return ['http:', 'https:'].includes(url.protocol);
  } catch (_error) {
    return false;
  }
}

function remoteImageProxyUrl(value) {
  return `/api/remote-image?url=${encodeURIComponent(value)}`;
}

function resolveProjectImageSource(source, project) {
  const raw = `${source ?? ''}`.trim();
  if (!raw)
    return '';
  if (isRemoteImageUrl(raw))
    return remoteImageProxyUrl(raw);

  if (raw.startsWith('file://')) {
    try {
      const url = new URL(raw);
      return `/api/thumbnail?path=${encodeURIComponent(decodeURIComponent(url.pathname))}`;
    } catch (_error) {
      return '';
    }
  }

  if (raw.startsWith('/'))
    return `/api/thumbnail?path=${encodeURIComponent(raw)}`;

  if (!project?.path)
    return '';
  return `/api/thumbnail?path=${encodeURIComponent(`${project.path}/${raw.replace(/^\.?\//, '')}`)}`;
}

function sanitizeMarkupNode(node, project) {
  if (node.nodeType === Node.TEXT_NODE)
    return;
  if (node.nodeType !== Node.ELEMENT_NODE) {
    node.remove();
    return;
  }

  const tag = node.tagName.toLowerCase();
  if (dropMarkupTags.has(tag)) {
    node.remove();
    return;
  }

  if (!allowedMarkupTags.has(tag)) {
    const children = [...node.childNodes];
    children.forEach(child => sanitizeMarkupNode(child, project));
    const fragment = document.createDocumentFragment();
    while (node.firstChild)
      fragment.append(node.firstChild);
    node.replaceWith(fragment);
    return;
  }

  const allowedAttributes = allowedMarkupAttributes[tag] ?? new Set();
  for (const attribute of [...node.attributes]) {
    const name = attribute.name.toLowerCase();
    if (name.startsWith('on') || !allowedAttributes.has(name)) {
      node.removeAttribute(attribute.name);
      continue;
    }

    if (tag === 'a' && name === 'href') {
      if (!isSafeLinkUrl(attribute.value)) {
        node.removeAttribute(attribute.name);
        continue;
      }
      node.setAttribute('target', '_blank');
      node.setAttribute('rel', 'noreferrer noopener');
    }

    if (tag === 'img' && name === 'src') {
      const resolved = resolveProjectImageSource(attribute.value, project);
      if (!resolved) {
        node.removeAttribute(attribute.name);
        continue;
      }
      node.setAttribute('src', resolved);
      node.setAttribute('loading', 'lazy');
      node.setAttribute('decoding', 'async');
    }
  }

  [...node.childNodes].forEach(child => sanitizeMarkupNode(child, project));
}

function createMarkupElement(text, fallback = '', className = '', project = app.selectedProject) {
  const source = typeof text === 'string' && text.trim() ? text : fallback;
  const element = document.createElement('div');
  if (className)
    element.className = className;

  /*
   * Wallpaper Engine project metadata commonly uses small HTML fragments for
   * labels, descriptions, and group headings. Render those fragments instead of
   * flattening them to text, but sanitize the fragment first so workshop data
   * cannot execute script in the local WebUI controller.
   *
   * Each <text> property carries a standalone HTML snippet.  Frequently the
   * author only wrote an opening <center> without a closing tag — the original
   * Wallpaper Engine concatenates all snippets into one document where a later
   * snippet supplies the missing </center>.  Since we render every snippet
   * independently, the browser parser can restructure invalid nesting (e.g.
   * <a><center> → auto-closes <a>).  Detect <center> in the raw source and
   * mirror its intent on the container so centering survives any parser
   * rearrangement.
   */
  const template = document.createElement('template');
  template.innerHTML = source || fallback || '';
  [...template.content.childNodes].forEach(child => sanitizeMarkupNode(child, project));
  element.append(template.content);
  if (!element.textContent.trim() && element.childElementCount === 0)
    element.textContent = fallback;

  if (/<center\b/i.test(source))
    element.classList.add('contains-center');

  return element;
}

function formatPathName(path) {
  if (!path)
    return '';
  return `${path}`.split('/').filter(Boolean).at(-1) ?? path;
}

function splitList(value) {
  if (Array.isArray(value))
    return [...new Set(value.map(item => `${item}`.trim()).filter(Boolean))];
  return [...new Set(`${value ?? ''}`.split(/[,\n;]/).map(item => item.trim()).filter(Boolean))];
}

function projectFilterTags(project) {
  return Array.isArray(project?.tags) && project.tags.length > 0
    ? project.tags.map(tag => `${tag}`.trim()).filter(Boolean)
    : ['Unspecified'];
}

function availableProjectTags(projects = []) {
  const tags = new Set(['Unspecified']);
  for (const project of projects) {
    for (const tag of projectFilterTags(project))
      tags.add(tag);
  }
  return [...tags].sort((left, right) => left.localeCompare(right));
}

function defaultBrowserFilterState(projects = []) {
  const state = {
    favoritesOnly: false,
    type: {
      scene: true,
      web: true,
      video: true,
    },
    contentrating: {
      Everyone: true,
      Questionable: true,
      Mature: false,
    },
    tags: Object.create(null),
  };
  for (const tag of availableProjectTags(projects))
    state.tags[tag] = true;
  return state;
}

function normalizeBrowserFilterState(serialized, projects = []) {
  let parsed = {};
  if (serialized) {
    try {
      parsed = typeof serialized === 'string' ? JSON.parse(serialized) : serialized;
    } catch (_error) {
      parsed = {};
    }
  }

  const state = defaultBrowserFilterState(projects);
  state.favoritesOnly = parsed?.favoritesOnly === true;
  for (const type of Object.keys(state.type)) {
    if (typeof parsed?.type?.[type] === 'boolean')
      state.type[type] = parsed.type[type];
  }
  for (const rating of contentRatings) {
    if (typeof parsed?.contentrating?.[rating] === 'boolean')
      state.contentrating[rating] = parsed.contentrating[rating];
  }
  for (const tag of Object.keys(parsed?.tags ?? {})) {
    const normalizedTag = `${tag}`.trim();
    if (normalizedTag)
      state.tags[normalizedTag] = typeof parsed.tags[tag] === 'boolean' ? parsed.tags[tag] : true;
  }
  return state;
}

function serializeBrowserFilterState(state) {
  const normalized = normalizeBrowserFilterState(state, app.projects);
  const payload = {
    favoritesOnly: normalized.favoritesOnly,
    type: {...normalized.type},
    contentrating: {...normalized.contentrating},
    tags: Object.create(null),
  };
  for (const tag of Object.keys(normalized.tags).sort((left, right) => left.localeCompare(right)))
    payload.tags[tag] = normalized.tags[tag];
  return JSON.stringify(payload);
}

function browserFilterFromControls() {
  const state = normalizeBrowserFilterState(app.browserFilterState, app.projects);
  state.favoritesOnly = dom.favoritesToggle.getAttribute('aria-pressed') === 'true';
  for (const control of dom.typeFilters)
    state.type[control.value] = control.checked;

  dom.dynamicFilters.querySelectorAll('input[data-filter-group]').forEach(control => {
    const group = control.dataset.filterGroup;
    const value = control.dataset.filterValue;
    if (!state[group])
      state[group] = {};
    state[group][value] = control.checked;
  });
  return state;
}

function persistBrowserFilterState() {
  const previous = app.browserFilterState?.contentrating;
  app.browserFilterState = browserFilterFromControls();
  if (contentRatings.some(rating => previous?.[rating] !== app.browserFilterState.contentrating[rating]))
    playlists.render();
  sendConfigPatch({
    'project-browser-filter-state': serializeBrowserFilterState(app.browserFilterState),
  });
}

function persistBrowserSortKey() {
  const key = browserSortKeys.has(dom.projectSort.value) ? dom.projectSort.value : 'name';
  sendConfigPatch({'project-browser-sort-key': key});
}

const applicationRuleConditionOptions = [
  ['0', 'Running'],
  ['1', 'Focused'],
  ['2', 'Maximized'],
  ['3', 'Fullscreen'],
  ['4', 'Playing audio'],
];

const applicationRulePlaybackOptions = [
  ['1', 'Mute'],
  ['3', 'Pause'],
  ['4', 'Stop (free memory)'],
];

function normalizeApplicationRules(value) {
  if (!Array.isArray(value))
    return [];
  return value
    .map(rule => ({
      name: `${rule?.name ?? rule?.application ?? ''}`.trim(),
      condition: Number.parseInt(`${rule?.condition ?? 0}`, 10),
      playback: Number.parseInt(`${rule?.playback ?? 1}`, 10),
    }))
    .filter(rule => rule.name);
}

function createRuleSelect(options, value, labelKeyPrefix) {
  const select = document.createElement('select');
  for (const [optionValue, fallback] of options) {
    const option = document.createElement('option');
    option.value = optionValue;
    option.textContent = tFallback(`${labelKeyPrefix}.${optionValue}`, fallback);
    select.append(option);
  }
  select.value = `${value}`;
  return select;
}

function readApplicationRules(control) {
  return [...control.querySelectorAll('.application-rule-row')]
    .map(row => ({
      name: row.querySelector('[data-rule-field="name"]')?.value?.trim() ?? '',
      condition: Number.parseInt(row.querySelector('[data-rule-field="condition"]')?.value ?? '0', 10),
      playback: Number.parseInt(row.querySelector('[data-rule-field="playback"]')?.value ?? '1', 10),
    }))
    .filter(rule => rule.name);
}

function addApplicationRuleRow(control, definition, rule = {}) {
  const row = document.createElement('div');
  row.className = 'application-rule-row';

  const name = document.createElement('input');
  name.type = 'text';
  name.spellcheck = false;
  name.dataset.ruleField = 'name';
  name.value = `${rule.name ?? ''}`;

  const condition = createRuleSelect(
    applicationRuleConditionOptions,
    rule.condition ?? 0,
    'settingOption.applicationRule.condition');
  condition.dataset.ruleField = 'condition';
  condition.setAttribute('aria-label', t('rule.condition'));

  const playback = createRuleSelect(
    applicationRulePlaybackOptions,
    rule.playback ?? 1,
    'settingOption.playback');
  playback.dataset.ruleField = 'playback';
  playback.setAttribute('aria-label', t('rule.playback'));

  const remove = document.createElement('button');
  remove.type = 'button';
  remove.className = 'icon-button secondary-button application-rule-remove';
  remove.textContent = '×';
  remove.title = t('action.removeRule');
  remove.setAttribute('aria-label', t('action.removeRule'));
  remove.addEventListener('click', () => {
    row.remove();
    scheduleConfigPatch(definition, readApplicationRules(control));
  });

  for (const field of [name, condition, playback])
    field.addEventListener('input', () => scheduleConfigPatch(definition, readApplicationRules(control)));
  condition.addEventListener('change', () => scheduleConfigPatch(definition, readApplicationRules(control)));
  playback.addEventListener('change', () => scheduleConfigPatch(definition, readApplicationRules(control)));

  row.append(name, condition, playback, remove);
  enhanceAllSelects(row);
  control.querySelector('.application-rule-list')?.append(row);
}

function renderApplicationRulesControl(control, definition, value) {
  const rules = normalizeApplicationRules(value);
  const list = control.querySelector('.application-rule-list');
  list?.replaceChildren();
  for (const rule of rules)
    addApplicationRuleRow(control, definition, rule);
}

function createApplicationRulesControl(definition) {
  const control = document.createElement('div');
  control.className = 'application-rules-control';
  const list = document.createElement('div');
  list.className = 'application-rule-list';

  const add = document.createElement('button');
  add.type = 'button';
  add.className = 'secondary-button application-rule-add';
  add.textContent = t('action.addRule');
  add.addEventListener('click', () => {
    addApplicationRuleRow(control, definition, {
      name: '',
      condition: 0,
      playback: 1,
    });
  });

  control.append(list, add);
  renderApplicationRulesControl(control, definition, app.global[definition.key]);
  return control;
}

function settingValue(definition, control) {
  switch (definition.type) {
  case 'boolean':
    return control.checked;
  case 'select':
    if (definition.valueType === 'integer') {
      const parsed = Number.parseInt(control.value || '0', 10);
      return Number.isFinite(parsed) ? parsed : 0;
    }
    return control.value ?? '';
  case 'number':
  case 'range':
    return Number.parseInt(control.value || '0', 10);
  case 'list':
    return splitList(control.value);
  case 'rules':
    return readApplicationRules(control);
  default:
    return control.value ?? '';
  }
}

function applySettingControlValue(definition, value) {
  const entry = app.settingControls.get(definition.key);
  if (!entry)
    return;
  const {control, output} = entry;
  switch (definition.type) {
  case 'boolean':
    control.checked = value === undefined && definition.defaultValue !== undefined
      ? Boolean(definition.defaultValue)
      : Boolean(value);
    break;
  case 'upscale':
    upscaleViews.get(control)(value ?? definition.defaultValue);
    break;
  case 'select':
    rebuildSelectOptions(definition, control, value ?? definition.defaultValue);
    break;
  case 'list':
    control.value = Array.isArray(value) ? value.join(', ') : `${value ?? ''}`;
    break;
  case 'rules':
    renderApplicationRulesControl(control, definition, value);
    break;
  default:
    control.value = value ?? definition.defaultValue ?? '';
    break;
  }
  if (output)
    output.textContent = `${control.value || 0}`;
}

function showAssetDirectory(state) {
  const path = state?.['resolved-scene-assets-directory'];
  const custom = state?.global?.['scene-assets-directory'];
  dom.sceneAssetsResolved.textContent = state?.['scene-assets-error'] || (path
    ? t(custom ? 'sceneAssets.selected' : 'sceneAssets.detected', {path})
    : t('sceneAssets.missing'));
}

function syncSceneAssets(state, selection, updateInput, warnIfMissing = true) {
  app.state['resolved-scene-assets-directory'] = state['resolved-scene-assets-directory'];
  app.state['scene-assets-error'] = state['scene-assets-error'];
  app.global['scene-assets-directory'] = state.global?.['scene-assets-directory'] ?? '';
  app.global['scene-shader-source'] = state.global?.['scene-shader-source'] ?? 'builtin';
  if (updateInput)
    dom.sceneAssetsDirectory.value = app.global['scene-assets-directory'];
  const source = app.settingControls.get('scene-shader-source').control;
  if (source.value !== app.global['scene-shader-source'])
    setSelectValue(source, app.global['scene-shader-source']);
  showAssetDirectory(state);
  reportRendererErrors(selection, state['renderer-errors'], state['renderer-error-targets']);
  if (state['scene-assets-error'])
    setStatus(state['scene-assets-error'], 'error');
  else if (warnIfMissing && app.global['scene-shader-source'] === 'library' &&
           !state['resolved-scene-assets-directory'] && !state['renderer-errors']?.length)
    showIssue(t('sceneAssets.noLibrary'));
}

async function refreshSceneAssets(request, updateInput, warnIfMissing = true) {
  // Validation can reject a path before it is stored. A failed first frame,
  // in contrast, leaves the requested configuration in effect. Read back
  // the accepted settings in either case without rebuilding other controls.
  const selection = app.settledSelectionRequest;
  try {
    const state = controlPayload(await requestJson('/api/state'));
    if (request !== app.assetRequest)
      return;
    syncSceneAssets(state, selection, updateInput, warnIfMissing);
    updateStateOutput();
  } catch (error) {
    setStatus(error.message, 'error');
  }
}

function applyAssetsDirectory(automatic = false) {
  const path = automatic ? '' : dom.sceneAssetsDirectory.value.trim();
  dom.sceneAssetsDirectory.value = path;
  return sendConfigPatch({'scene-assets-directory': path});
}

async function chooseAssetsDirectory() {
  const button = dom.sceneAssetsChoose;
  if (button.disabled)
    return;
  const controls = [button, dom.sceneAssetsDirectory, dom.sceneAssetsAuto, dom.sceneAssetsApply];
  for (const control of controls)
    control.disabled = true;
  button.textContent = t('sceneAssets.choosing');
  try {
    const {path} = await requestJson('/api/scene-assets/choose-directory', {
      method: 'POST',
      body: JSON.stringify({locale: app.locale}),
    });
    if (path) {
      dom.sceneAssetsDirectory.value = path;
      await sendConfigPatch({'scene-assets-directory': path});
    }
  } catch (error) {
    setStatus(t('sceneAssets.chooseError', {error: error.message}), 'error');
  } finally {
    for (const control of controls)
      control.disabled = false;
    button.textContent = t('sceneAssets.choose');
  }
}

async function sendConfigPatch(patch, afterSave = null) {
  const assets = ['scene-assets-directory', 'scene-shader-source']
    .some(key => Object.hasOwn(patch, key));
  const request = assets ? ++app.assetRequest : 0;
  const directory = patch['scene-assets-directory'];
  let applied = false;
  if (assets)
    app.rendererErrors.clear();
  Object.assign(app.global, patch);
  if (GFX_QUALITY_BUNDLE_KEYS.some(key => Object.prototype.hasOwnProperty.call(patch, key)))
    syncGfxQualityControl();
  updateStateOutput();
  setLocalizedStatus('status.saving', 'working');
  try {
    await requestJson('/api/config', {
      method: 'POST',
      body: JSON.stringify(patch),
    });
    if (!assets || request === app.assetRequest) {
      setLocalizedStatus('status.saved', 'ok');
      applied = true;
      await afterSave?.();
    }
  } catch (error) {
    if (!assets || request === app.assetRequest)
      setStatus(error.message, 'error', error.target);
  } finally {
    if (assets && request === app.assetRequest)
      await refreshSceneAssets(request, directory === dom.sceneAssetsDirectory.value, applied);
  }
}

async function resetAllDefaults() {
  if (!await confirmAction(t('action.restoreDefaults'), t('confirm.restoreDefaults')))
    return;

  setLocalizedStatus('status.restoringDefaults', 'working');
  try {
    await requestJson('/api/config', {
      method: 'POST',
      body: JSON.stringify({'reset-defaults': true}),
    });
    app.selectedProject = null;
    app.selectedOverrides = {};
    app.browserFilterState = null;
    app.propertySections = [];
    await refreshState({projects: true});
    setLocalizedStatus('status.defaultsRestored', 'ok');
  } catch (error) {
    setStatus(error.message, 'error', error.target);
  }
}

function scheduleConfigPatch(definition, value) {
  if (app.populatingSettings)
    return;

  if (definition.persist === false) {
    definition.applyLocal?.(value);
    return;
  }

  const patch = {[definition.key]: value};
  const delay = definition.debounce ?? (definition.type === 'text' || definition.type === 'list' ? 500 : 0);
  const existingTimer = app.configTimers.get(definition.key);
  if (existingTimer)
    window.clearTimeout(existingTimer);

  const run = () => {
    app.configTimers.delete(definition.key);
    sendConfigPatch(patch, definition.afterSave);
  };

  if (delay > 0)
    app.configTimers.set(definition.key, window.setTimeout(run, delay));
  else
    run();
}

const upscaleViews = new WeakMap();

function setSettingName(element, setting) {
  element.textContent = settingName(setting);
  if (setting.experimental) {
    const badge = document.createElement('small');
    badge.className = 'upscale-badge';
    badge.textContent = t('section.experimental');
    element.append(badge);
  }
}

function createUpscaleControl(setting, label, save, allowInherit = false) {
  const group = document.createElement('div');
  group.className = 'upscale-controls';
  group.setAttribute('role', 'group');
  const details = document.createElement('div');
  details.className = 'upscale-details';
  const editor = createUpscaleEditor();
  let current;

  function choose(value) {
    render(value);
    save(value);
  }

  function createField(key, choices) {
    const row = document.createElement('div');
    row.className = 'upscale-field';
    const caption = key === 'scheme' ? label : document.createElement('span');
    const control = document.createElement(key === 'quality' ? 'div' : 'select');
    row.append(caption, control);
    if (key === 'quality') {
      control.className = 'upscale-quality';
      control.dataset.field = key;
      control.setAttribute('role', 'group');
      for (const quality of choices.keys()) {
        const button = document.createElement('button');
        button.className = 'secondary-button';
        button.type = 'button';
        button.dataset.quality = quality;
        const name = document.createElement('span');
        name.textContent = quality;
        button.append(name, document.createElement('small'));
        button.addEventListener('click', () => {
          if (button.getAttribute('aria-pressed') !== 'true')
            choose(Number(button.value));
        });
        control.append(button);
      }
    } else {
      if (key === 'scheme') {
        control.dataset.upscale = setting.key;
        control.addEventListener('change', () => choose(current.options.get(control.value).id));
      } else {
        control.dataset.field = key;
        control.addEventListener('change', () => choose(Number(control.value)));
      }
      enhanceSelect(control);
    }
    return {row, caption, control};
  }

  function labelField(field, key) {
    const caption = t('upscale.' + key);
    field.caption.textContent = caption;
    field.control.setAttribute('aria-label', t('upscale.field', {setting: settingName(setting), field: caption}));
  }

  const scheme = createField('scheme');
  group.append(scheme.row, details);
  const fields = new Map();

  function render(value) {
    current = editor(value, allowInherit ? app.global[setting.key] ?? 0 : null, t);
    group.setAttribute('aria-label', settingName(setting));
    scheme.control.setAttribute('aria-label', settingName(setting));
    scheme.control.replaceChildren(...Array.from(current.options, ([name, {label}]) => new Option(label, name)));
    setSelectValue(scheme.control, current.scheme);

    // Keep the focused trigger or button mounted when its choices change.
    // In particular, turning RCAS on adds one field below the active filter.
    for (const [key, field] of fields) {
      if (!current.fields.some(item => item.key === key)) {
        field.row.remove();
        fields.delete(key);
      }
    }
    for (const {key, value, choices} of current.fields) {
      if (!fields.has(key)) {
        const field = createField(key, choices);
        fields.set(key, field);
        details.append(field.row);
      }
      const field = fields.get(key);
      labelField(field, key);
      const {control} = field;
      if (key === 'quality') {
        for (const button of control.children) {
          const {quality} = button.dataset;
          button.value = choices.get(quality);
          button.setAttribute('aria-pressed', String(quality === value));
          button.lastElementChild.textContent = t('upscale.primary', {model: quality === 'HQ' ? 'VL' : 'M'});
        }
      } else {
        control.replaceChildren(...Array.from(choices, ([name, id]) =>
          new Option(upscaleOptionLabel(key, name, t), id)));
        setSelectValue(control, current.id);
      }
    }
    details.hidden = !fields.size;
  }

  upscaleViews.set(group, render);
  return group;
}

function createSettingRow(definition) {
  const hasMultipleControls = definition.type === 'upscale' || definition.type === 'rules' ||
    definition.key === 'wallpaper-transition';
  const row = document.createElement(hasMultipleControls ? 'div' : 'label');
  row.className = 'setting-row';
  if (definition.type === 'upscale')
    row.classList.add('upscale-setting');

  const label = document.createElement('span');
  label.className = 'setting-label';
  const name = document.createElement('span');
  name.className = 'setting-name';
  setSettingName(name, definition);
  label.append(name);
  let note = null;
  if (definition.note) {
    note = document.createElement('span');
    note.className = 'setting-note';
    note.textContent = settingNote(definition);
    label.append(note);
  }

  const controlWrap = document.createElement(hasMultipleControls ? 'div' : 'span');
  controlWrap.className = 'setting-control';
  let control;
  let output = null;

  if (definition.type === 'upscale') {
    control = createUpscaleControl(definition, label, value => scheduleConfigPatch(definition, value));
    upscaleViews.get(control)(app.global[definition.key]);
  } else if (definition.type === 'select') {
    control = document.createElement('select');
    rebuildSelectOptions(definition, control, app.global[definition.key]);
    control.addEventListener('change', () => scheduleConfigPatch(definition, settingValue(definition, control)));
  } else if (definition.type === 'boolean') {
    control = document.createElement('input');
    control.type = 'checkbox';
    control.addEventListener('change', () => scheduleConfigPatch(definition, settingValue(definition, control)));
  } else if (definition.type === 'range') {
    control = document.createElement('input');
    control.type = 'range';
    control.min = `${definition.min}`;
    control.max = `${definition.max}`;
    control.step = `${definition.step ?? 1}`;
    output = document.createElement('span');
    output.className = 'value-output';
    control.addEventListener('input', () => {
      output.textContent = control.value;
      scheduleConfigPatch(definition, settingValue(definition, control));
    });
  } else if (definition.type === 'list') {
    control = document.createElement('textarea');
    control.spellcheck = false;
    control.addEventListener('input', () => scheduleConfigPatch(definition, settingValue(definition, control)));
  } else if (definition.type === 'rules') {
    control = createApplicationRulesControl(definition);
  } else {
    control = document.createElement('input');
    control.type = definition.type === 'number' ? 'number' : 'text';
    if (definition.min !== undefined)
      control.min = `${definition.min}`;
    if (definition.max !== undefined)
      control.max = `${definition.max}`;
    if (definition.step !== undefined)
      control.step = `${definition.step}`;
    control.addEventListener('input', () => scheduleConfigPatch(definition, settingValue(definition, control)));
  }

  controlWrap.append(control);
  if (output)
    controlWrap.append(output);
  if (definition.type !== 'upscale')
    row.append(label);
  row.append(controlWrap);
  app.settingControls.set(definition.key, {definition, control, output, name, note});
  return row;
}

function buildSettings() {
  for (const definition of SETTINGS) {
    if (displaySettingsHiddenFromSettingsPage.has(definition.key))
      continue;
    const target = document.querySelector(`.setting-list[data-section="${definition.section}"]`);
    target?.append(createSettingRow(definition));
  }
  setupTransitionPreview();
  updateEmptySettingSections();
  buildSettingsNavigation();
}

function showSettingsPage(page) {
  for (const section of dom.settingsForm.children)
    section.hidden = section.dataset.page !== page;
  for (const tab of dom.settingsNav.querySelectorAll('button[data-page]')) {
    if (tab.dataset.page === page)
      tab.setAttribute('aria-current', 'page');
    else
      tab.removeAttribute('aria-current');
  }
  setSelectValue(dom.settingsCategory, page);
  dom.settingsForm.scrollTop = 0;
}

function buildSettingsNavigation() {
  const icons = {
    library: 'M3 6a2 2 0 0 1 2-2h5l2 3h7a2 2 0 0 1 2 2v10a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1Zm0 5h18',
    general: 'M4 7h6m5 0h5M4 17h3m5 0h8M15 7a2.5 2.5 0 1 1-5 0a2.5 2.5 0 1 1 5 0M12 17a2.5 2.5 0 1 1-5 0a2.5 2.5 0 1 1 5 0',
    web: 'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M3 12h18M12 3c-5 5-5 13 0 18 5-5 5-13 0-18',
    scene: 'M5 3h14q2 0 2 2v14q0 2-2 2H5q-2 0-2-2V5q0-2 2-2ZM3 16l5-5 5 5 3-3 5 5M16 8a1 1 0 1 1-2 0a1 1 0 1 1 2 0',
    playback: 'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0ZM10 8l6 4-6 4Z',
    experimental: 'M9 3h6M10 3v7L4 20h16l-6-10V3M8 14h8',
    developer: 'm7 7-5 5 5 5m10-10 5 5-5 5M14 4l-4 16',
  };
  const picker = dom.settingsCategory;
  for (const [page, path] of Object.entries(icons)) {
    const sections = dom.settingsForm.querySelectorAll(`[data-page="${page}"]:not(.is-empty)`);
    if (!sections.length)
      continue;
    const key = 'section.' + page;
    const option = new Option(t(key), page);
    option.dataset.i18n = key;
    picker.add(option);
    const button = iconButton(path, t(key), 'tab');
    button.dataset.page = page;
    button.dataset.i18nTitle = button.dataset.i18nAriaLabel = key;
    button.setAttribute('aria-controls', 'settingsForm');
    const label = document.createElement('span');
    label.dataset.i18n = key;
    label.textContent = t(key);
    button.append(label);
    button.addEventListener('click', () => showSettingsPage(page));
    dom.settingsNav.append(button);
  }
  picker.addEventListener('change', () => showSettingsPage(picker.value));
  showSettingsPage(picker.value);
}

function setupTransitionPreview() {
  const effect = app.settingControls.get('wallpaper-transition');
  const duration = app.settingControls.get('wallpaper-transition-duration').control;
  const preview = document.createElement('button');
  preview.type = 'button';
  preview.className = 'icon-button transition-preview';
  preview.dataset.i18nTitle = preview.dataset.i18nAriaLabel = 'action.previewTransition';
  preview.innerHTML = '<span class="sunrise"></span><span class="night"></span>';
  effect.name.parentElement.classList.add('transition-label');
  effect.name.after(preview);
  effect.preview = preview;

  // Local samples allow replay without changing the selected project or
  // launching another renderer. The upper layer is the last visible sample.
  function play() {
    const selection = Number(effect.control.value);
    if (!selection)
      return;
    const mode = selection === 9 ? 1 + Math.floor(Math.random() * 8) : selection;
    const [incoming, outgoing] = preview.children;
    for (const layer of preview.children)
      layer.getAnimations().forEach(animation => animation.cancel());
    preview.append(incoming);
    preview.classList.add('is-playing');
    const timing = {duration: Number(duration.value), easing: 'cubic-bezier(.333, 0, .667, 1)'};
    const circle = ['circle(0%)', 'circle(71%)'];
    let animation;
    if (mode >= 2 && mode <= 5) {
      const [x, y] = [[100, 0], [-100, 0], [0, 100], [0, -100]][mode - 2];
      outgoing.animate({transform: ['none', `translate(${-x}%, ${-y}%)`]}, timing);
      animation = incoming.animate({transform: [`translate(${x}%, ${y}%)`, 'none']}, timing);
    } else if (mode === 6) {
      animation = incoming.animate({clipPath: circle}, timing);
    } else if (mode === 7) {
      animation = outgoing.animate({clipPath: circle.reverse(), zIndex: [1, 1]}, timing);
    } else if (mode === 8) {
      const edge = preview.clientWidth + preview.clientHeight;
      animation = incoming.animate({clipPath: [
        'polygon(0 0, 0 0, 0 0)', `polygon(0 0, ${edge}px 0, 0 ${edge}px)`,
      ]}, timing);
    } else {
      animation = incoming.animate({opacity: [0, 1]}, timing);
    }
    animation.onfinish = () => preview.classList.remove('is-playing');
  }

  preview.addEventListener('click', play);
  for (const control of [effect.control, duration]) {
    control.addEventListener('change', () => {
      updateTransitionControls();
      if (!window.matchMedia('(prefers-reduced-motion: reduce)').matches)
        play();
    });
  }
}

function updateTransitionControls() {
  const effect = app.settingControls.get('wallpaper-transition');
  const duration = app.settingControls.get('wallpaper-transition-duration').control;
  const off = effect.control.value === '0';
  effect.preview.hidden = off;
  duration.closest('.setting-row').hidden = off;
}

function updateEmptySettingSections() {
  document.querySelectorAll('.settings-section').forEach(section => {
    if (section === dom.library) {
      section.classList.remove('is-empty');
      return;
    }
    const hasRows = Boolean(section.querySelector('.setting-row'));
    const hasDetails = Boolean(section.querySelector('.state-details'));
    section.classList.toggle('is-empty', !hasRows && !hasDetails);
  });
}

function updateSettingTexts() {
  for (const {definition, control, name, note} of app.settingControls.values()) {
    setSettingName(name, definition);
    if (note)
      note.textContent = settingNote(definition);
    if (definition.type === 'upscale') {
      upscaleViews.get(control)(app.global[definition.key]);
    } else if (definition.type === 'select') {
      rebuildSelectOptions(definition, control, control.value);
    } else if (definition.type === 'rules') {
      renderApplicationRulesControl(control, definition, readApplicationRules(control));
    }
  }
}

function populateSettings() {
  app.populatingSettings = true;
  for (const definition of SETTINGS) {
    const value = definition.persist === false && typeof definition.currentValue === 'function'
      ? definition.currentValue()
      : app.global[definition.key];
    applySettingControlValue(definition, value);
  }
  updateTransitionControls();
  updatePlaylistStatus(app.state.playlist);
  app.populatingSettings = false;
}

function normalizePropertyValue(type, value, fallback = null) {
  switch (type) {
  case 'bool':
    if (typeof value === 'boolean')
      return value;
    if (typeof value === 'number')
      return Math.abs(value) >= 0.0001;
    if (typeof value === 'string') {
      const normalized = value.trim().toLowerCase();
      if (['', '0', 'false', 'off', 'no'].includes(normalized))
        return false;
      if (['1', 'true', 'on', 'yes'].includes(normalized))
        return true;
    }
    return Boolean(fallback);
  case 'slider': {
    const parsed = typeof value === 'number' ? value : Number.parseFloat(`${value ?? ''}`.trim());
    if (Number.isFinite(parsed))
      return parsed;
    return Number.isFinite(fallback) ? fallback : 0;
  }
  case 'color':
    if (Array.isArray(value))
      return value.map(component => `${component}`).join(' ');
    if (typeof value === 'string')
      return value.trim();
    if (typeof value === 'number' && Number.isFinite(value))
      return `${value}`;
    return typeof fallback === 'string' ? fallback : '';
  case 'combo':
  case 'directory':
  case 'file':
  case 'group':
  case 'scenetexture':
  case 'text':
  case 'textinput':
    if (typeof value === 'string')
      return value;
    if (typeof value === 'number' && Number.isFinite(value))
      return `${value}`;
    if (typeof value === 'boolean')
      return value ? 'true' : 'false';
    return typeof fallback === 'string' ? fallback : '';
  default:
    return value ?? fallback;
  }
}

function propertyValuesEqual(type, left, right) {
  const normalizedLeft = normalizePropertyValue(type, left);
  const normalizedRight = normalizePropertyValue(type, right);
  if (type === 'slider')
    return Math.abs(normalizedLeft - normalizedRight) < 0.0001;
  return normalizedLeft === normalizedRight;
}

function resolvePropertyValue(property, overrides = {}) {
  const hasOverride = Object.prototype.hasOwnProperty.call(overrides, property.name);
  return normalizePropertyValue(
    property.type,
    hasOverride ? overrides[property.name] : property.defaultValue,
    property.defaultValue,
  );
}

function payloadToOverrides(project, payload) {
  const source = parseJsonObject(payload);
  const overrides = {};
  for (const property of project?.sceneProperties ?? []) {
    if (!property.editable)
      continue;
    if (!Object.prototype.hasOwnProperty.call(source, property.name))
      continue;
    const entry = source[property.name];
    const value = entry && typeof entry === 'object' && !Array.isArray(entry) && Object.prototype.hasOwnProperty.call(entry, 'value')
      ? entry.value
      : entry;
    overrides[property.name] = normalizePropertyValue(property.type, value, property.defaultValue);
  }
  return overrides;
}

function normalizeWebFilesystemPropertyValue(value) {
  if (typeof value !== 'string')
    return value;
  const trimmed = value.trim();
  if (!trimmed)
    return '';
  if (/^[A-Za-z]:[\\/]/.test(trimmed))
    return trimmed;
  if (trimmed.startsWith('/'))
    return trimmed.replace(/^\/+/, '');
  return trimmed;
}

function buildSceneUserPropertyPayload(project, overrides = {}) {
  const payload = {};
  for (const property of project?.sceneProperties ?? []) {
    if (!property.editable)
      continue;
    if (!Object.prototype.hasOwnProperty.call(overrides, property.name))
      continue;
    const value = normalizePropertyValue(property.type, overrides[property.name], property.defaultValue);
    if (propertyValuesEqual(property.type, value, property.defaultValue))
      continue;
    payload[property.name] = {
      type: property.type,
      value,
    };
  }
  return payload;
}

function buildWebUserPropertyPayload(project, overrides = {}) {
  const payload = {};
  for (const property of project?.sceneProperties ?? []) {
    if (!property.editable)
      continue;
    let value = resolvePropertyValue(property, overrides);
    const entry = {value};
    if (['file', 'directory', 'scenetexture'].includes(property.type)) {
      value = normalizeWebFilesystemPropertyValue(value);
      entry.value = value;
    }
    if (property.type === 'combo') {
      const option = property.options.find(item => item.value === `${value}`);
      if (option) {
        entry.value = option.rawValue;
        entry.text = option.text;
      }
    }
    payload[property.name] = entry;
  }
  return payload;
}

function buildUserPropertyPayload(project, overrides = {}) {
  if (project?.type === 'web')
    return buildWebUserPropertyPayload(project, overrides);
  if (project?.type === 'scene')
    return buildSceneUserPropertyPayload(project, overrides);
  return {};
}

function currentConfigDisplayKey() {
  return `${app.global?.['current-config-display-key'] ?? ''}`.trim();
}

function multiDisplayMode() {
  return app.global?.['multi-display-mode'] === 'independent' ? 'independent' : 'clone';
}

function perOutputProjects() {
  const value = app.global?.['per-output-projects'];
  return value && typeof value === 'object' && !Array.isArray(value) ? value : {};
}

function savedProjectsForDisplay(displayKey, projects = perOutputProjects()) {
  const entry = projects[displayKey];
  const saved = entry?.['saved-projects'] ?? entry?.savedProjects;
  return saved && typeof saved === 'object' && !Array.isArray(saved) ? saved : {};
}

function storedOverridesForProject(displayKey, project) {
  const stored = savedProjectsForDisplay(displayKey)[project.path];
  const payload = stored?.['user-properties'] ?? stored?.userProperties;
  return payload ? payloadToOverrides(project, payload) : {};
}

function setStoredPayloadForProject(displayKey, project, payload) {
  if (!displayKey)
    return;
  const entry = {
    ...perOutputEntryByKey(displayKey),
    'project-path': project.path,
    'project-type': project.type,
    'saved-projects': {
      ...savedProjectsForDisplay(displayKey),
      [project.path]: {
        ...savedProjectsForDisplay(displayKey)[project.path],
        'project-type': project.type, 'user-properties': payload,
      },
    },
  };
  delete entry.savedProjects;
  delete entry['user-properties'];
  delete entry.userProperties;
  app.global['per-output-projects'] = {...perOutputProjects(), [displayKey]: entry};
  updateStateOutput();
}

function sortedLiveOutputs() {
  return [...(app.state?.outputs ?? [])]
    .filter(output => outputDisplayKey(output))
    .sort((left, right) => {
      const leftX = Number(left?.x ?? 0);
      const rightX = Number(right?.x ?? 0);
      const leftY = Number(left?.y ?? 0);
      const rightY = Number(right?.y ?? 0);
      const leftIndex = Number(left?.monitorIndex ?? 0);
      const rightIndex = Number(right?.monitorIndex ?? 0);
      return leftY - rightY || leftX - rightX || leftIndex - rightIndex || outputConsumerId(left) - outputConsumerId(right);
    });
}

function outputPixelSize(output) {
  const width = Number(output?.physicalWidth ?? output?.routeWidth ?? output?.logicalWidth ?? 0);
  const height = Number(output?.physicalHeight ?? output?.routeHeight ?? output?.logicalHeight ?? 0);
  return {
    width: Number.isFinite(width) && width > 0 ? width : 1920,
    height: Number.isFinite(height) && height > 0 ? height : 1080,
  };
}

function primaryDisplayKey(outputs = sortedLiveOutputs()) {
  const configured = `${app.global?.['primary-display-key'] ?? ''}`.trim();
  if (configured && (outputs.length === 0 || outputs.some(output => outputDisplayKey(output) === configured)))
    return configured;
  const reportedPrimary = outputs.find(output => output?.primary);
  return outputDisplayKey(reportedPrimary ?? outputs[0]);
}

function selectedDisplayKey(outputs = sortedLiveOutputs()) {
  const current = currentConfigDisplayKey();
  if (current && outputs.some(output => outputDisplayKey(output) === current))
    return current;
  return primaryDisplayKey(outputs);
}

function wallpaperTargetDisplayKey(outputs = sortedLiveOutputs()) {
  return multiDisplayMode() === 'clone'
    ? primaryDisplayKey(outputs)
    : selectedDisplayKey(outputs);
}

function outputByDisplayKey(displayKey, outputs = sortedLiveOutputs()) {
  return outputs.find(output => outputDisplayKey(output) === displayKey) ?? null;
}

function wallpaperTargetOutput(outputs = sortedLiveOutputs()) {
  return outputByDisplayKey(wallpaperTargetDisplayKey(outputs), outputs);
}

function perOutputEntryByKey(displayKey) {
  if (!displayKey)
    return {};
  const entry = perOutputProjects()[displayKey];
  return entry && typeof entry === 'object' && !Array.isArray(entry) ? entry : {};
}

function projectPathFromOutputEntry(entry) {
  return entry?.['project-path'] ?? entry?.projectPath ?? '';
}

function displayPreviewProjectForOutput(output, outputs) {
  const sourceOutput = multiDisplayMode() === 'clone'
    ? outputByDisplayKey(primaryDisplayKey(outputs), outputs)
    : output;
  const projectPath = projectPathFromOutputEntry(
    perOutputEntryByKey(outputDisplayKey(sourceOutput)),
  );
  return projectPath ? projectByPath(projectPath) : null;
}

function projectPreviewImageSource(project) {
  return project?.previewPath
    ? `/api/thumbnail?path=${encodeURIComponent(project.previewPath)}`
    : '';
}

function perOutputMuted(displayKey) {
  const entry = perOutputEntryByKey(displayKey);
  if (typeof entry.mute === 'boolean')
    return entry.mute;
  if (typeof entry.muted === 'boolean')
    return entry.muted;
  return false;
}

function displayPatch(patch) {
  sendConfigPatch(patch, () => refreshState());
  renderDisplayModal();
}

function setDisplayMode(mode) {
  const outputs = sortedLiveOutputs();
  const normalized = mode === 'independent' ? 'independent' : 'clone';
  const selectedKey = selectedDisplayKey(outputs);
  const patch = {'multi-display-mode': normalized};
  if (normalized === 'independent' && selectedKey)
    patch['current-config-display-key'] = selectedKey;
  displayPatch(patch);
  syncSelectedProjectFromState();
}

function selectDisplayForWallpaper(displayKey) {
  if (!displayKey)
    return;
  if (multiDisplayMode() === 'clone')
    return;
  displayPatch({'current-config-display-key': displayKey});
  syncSelectedProjectFromState();
}

function setPrimaryDisplay(displayKey) {
  if (!displayKey)
    return;
  displayPatch({'primary-display-key': displayKey});
  syncSelectedProjectFromState();
}

async function togglePerOutputMute(displayKey) {
  if (!displayKey)
    return;
  const previous = perOutputEntryByKey(displayKey);
  const mute = !perOutputMuted(displayKey);
  const entry = {...previous, mute};
  app.global['per-output-projects'] = {...perOutputProjects(), [displayKey]: entry};
  renderPlaybackControls();
  renderDisplayModal();
  updateStateOutput();
  try {
    await requestJson('/api/wallpaper/mute', {
      method: 'POST',
      body: JSON.stringify({displayKey, mute}),
    });
  } catch (error) {
    if (perOutputEntryByKey(displayKey) === entry) {
      app.global['per-output-projects'] = {...perOutputProjects(), [displayKey]: previous};
      renderPlaybackControls();
      renderDisplayModal();
      updateStateOutput();
      setStatus(error.message, 'error', error.target);
    }
  }
}

async function sendWallpaperChange(request, path, payload) {
  try {
    await requestJson(path, {method: 'POST', body: JSON.stringify(payload)});
    if (request === app.selectionRequest)
      app.rendererErrors.clear();
  } finally {
    // A superseded request must never restart polling for a newer change.
    if (request === app.selectionRequest)
      app.settledSelectionRequest = request;
  }
}

function updateScreenshotButton() {
  const button = dom.displayScreenshotButton;
  button.disabled = app.screenshotPending || !activeProjectPath();
  button.setAttribute('aria-busy', String(app.screenshotPending));
  button.querySelector('span').textContent = t(app.screenshotPending ? 'display.capturing' : 'action.downloadScreenshot');
}

async function downloadWallpaperScreenshot() {
  const displayKey = outputDisplayKey(wallpaperTargetOutput());
  if (!displayKey || app.screenshotPending)
    return;

  app.screenshotPending = true;
  dom.displayScreenshotStatus.textContent = '';
  updateScreenshotButton();
  try {
    const query = new URLSearchParams({displayKey});
    const response = await fetch(`/api/wallpaper/screenshot?${query}`, {cache: 'no-store'});
    if (!response.ok || response.headers.get('Content-Type') !== 'image/png') {
      const reason = {404: 'display.frameUnavailable', 409: 'display.frameUnavailable', 429: 'display.captureBusy'};
      throw new Error(reason[response.status] ?? 'display.captureFailed');
    }
    const url = URL.createObjectURL(await response.blob());
    const link = document.createElement('a');
    link.href = url;
    link.download = 'vivid-wallpaper.png';
    link.click();
    window.setTimeout(() => URL.revokeObjectURL(url), 1000);
  } catch (error) {
    if (displayKey === wallpaperTargetDisplayKey())
      dom.displayScreenshotStatus.textContent = tFallback(error.message, t('display.captureFailed'));
  } finally {
    app.screenshotPending = false;
    updateScreenshotButton();
  }
}

async function removeWallpaperForCurrentDisplay() {
  const displayKey = outputDisplayKey(wallpaperTargetOutput());
  if (!displayKey)
    return;

  const request = ++app.selectionRequest;
  if (app.pendingPropertyEdit?.displayKey === displayKey) {
    window.clearTimeout(app.propertyTimer);
    app.propertyTimer = 0;
    app.pendingPropertyEdit = null;
  }
  setLocalizedStatus('status.removingWallpaper', 'working');
  try {
    await sendWallpaperChange(request, '/api/wallpaper/remove', {displayKey});
    if (request !== app.selectionRequest)
      return;
    const projects = {...perOutputProjects()};
    delete projects[displayKey];
    app.global['per-output-projects'] = projects;
    app.selectedProject = null;
    app.selectedOverrides = {};
    setLocalizedStatus('status.wallpaperRemoved', 'ok');
    populateSettings();
    syncSelectedProjectFromState();
    renderDisplayModal();
  } catch (error) {
    if (request === app.selectionRequest)
      setStatus(error.message, 'error', error.target);
  }
}

function monitorLayoutStyle(output, bounds) {
  const box = bounds.boxes.get(outputDisplayKey(output)) ?? {
    x: 0,
    y: 0,
    ...outputPixelSize(output),
  };
  return [
    `left:${(box.x / bounds.width) * 100}%`,
    `top:${(box.y / bounds.height) * 100}%`,
    `width:${(box.width / bounds.width) * 100}%`,
    `height:${(box.height / bounds.height) * 100}%`,
  ].join(';');
}

function outputBounds(outputs) {
  /*
   * The producer exposes x/y in compositor logical coordinates, while the
   * labels users care about are physical render sizes. A scaled 3200x2000
   * monitor can therefore have a smaller logical width than an unscaled
   * 1920x1080 monitor. Build a visual grid from the logical topology, but size
   * each cell from physical pixels so the chooser matches the displayed
   * resolution instead of the desktop scale factor.
   */
  const logicalX = [...new Set(outputs.map(output => Number(output?.x ?? 0)))]
    .sort((left, right) => left - right);
  const logicalY = [...new Set(outputs.map(output => Number(output?.y ?? 0)))]
    .sort((left, right) => left - right);
  const columnWidths = logicalX.map(x => Math.max(
    1,
    ...outputs
      .filter(output => Number(output?.x ?? 0) === x)
      .map(output => outputPixelSize(output).width),
  ));
  const rowHeights = logicalY.map(y => Math.max(
    1,
    ...outputs
      .filter(output => Number(output?.y ?? 0) === y)
      .map(output => outputPixelSize(output).height),
  ));
  const columnOffsets = [];
  const rowOffsets = [];
  let offset = 0;
  for (const width of columnWidths) {
    columnOffsets.push(offset);
    offset += width;
  }
  offset = 0;
  for (const height of rowHeights) {
    rowOffsets.push(offset);
    offset += height;
  }

  const boxes = new Map();
  let maxX = 1;
  let maxY = 1;
  for (const output of outputs) {
    const size = outputPixelSize(output);
    const x = Number(output?.x ?? 0);
    const y = Number(output?.y ?? 0);
    const column = Math.max(0, logicalX.indexOf(x));
    const row = Math.max(0, logicalY.indexOf(y));
    const box = {
      x: columnOffsets[column] ?? 0,
      y: rowOffsets[row] ?? 0,
      width: size.width,
      height: size.height,
    };
    boxes.set(outputDisplayKey(output), box);
    maxX = Math.max(maxX, box.x + box.width);
    maxY = Math.max(maxY, box.y + box.height);
  }
  return {
    boxes,
    width: maxX,
    height: maxY,
    aspect: maxX / maxY,
  };
}

function cloneDisplayBadge(output, outputs) {
  const primaryKey = primaryDisplayKey(outputs);
  const key = outputDisplayKey(output);
  if (key === primaryKey)
    return '1';
  const cloneOutputs = outputs.filter(item => outputDisplayKey(item) !== primaryKey);
  return `c${cloneOutputs.findIndex(item => outputDisplayKey(item) === key) + 1}`;
}

let displayActions;

function createDisplayActionMenu(output, outputs) {
  const menu = document.createElement('div');
  menu.className = 'display-monitor-menu';

  const trigger = document.createElement('button');
  trigger.type = 'button';
  trigger.className = 'display-monitor-menu-button';
  trigger.title = t('display.menu');
  trigger.setAttribute('aria-label', t('display.menu'));
  trigger.innerHTML = `
    <svg class="icon" viewBox="0 0 24 24" aria-hidden="true">
      <path d="m6 9 6 6 6-6"></path>
    </svg>
  `;

  const list = document.createElement('div');
  list.className = 'display-monitor-menu-list';
  const popup = createPopup(trigger, list, {
    end: true, above: true,
    onClose() { displayActions = null; },
  });
  const key = outputDisplayKey(output);

  if (multiDisplayMode() === 'clone') {
    const item = document.createElement('button');
    item.type = 'button';
    item.className = 'display-monitor-menu-item';
    item.textContent = t('display.setPrimary');
    item.disabled = key === primaryDisplayKey(outputs);
    item.addEventListener('click', event => {
      event.stopPropagation();
      setPrimaryDisplay(key);
      closeDisplayMenus();
    });
    list.append(item);
  } else {
    const item = document.createElement('button');
    item.type = 'button';
    item.className = 'display-monitor-menu-item';
    item.textContent = perOutputMuted(key) ? t('display.muted') : t('display.toggleMute');
    item.addEventListener('click', event => {
      event.stopPropagation();
      togglePerOutputMute(key);
      closeDisplayMenus();
    });
    list.append(item);
  }

  trigger.addEventListener('click', event => {
    event.stopPropagation();
    if (displayActions === popup) {
      popup.close();
    } else {
      closeDisplayMenus();
      displayActions = popup;
      popup.open();
    }
  });

  menu.append(trigger, list);
  return menu;
}

function createDisplayMonitor(output, outputs, bounds, index) {
  const key = outputDisplayKey(output);
  const selectedKey = selectedDisplayKey(outputs);
  const isClone = multiDisplayMode() === 'clone';
  const isPrimary = key === primaryDisplayKey(outputs);
  const button = document.createElement('button');
  button.type = 'button';
  button.className = 'display-monitor';
  button.dataset.displayKey = key;
  button.classList.toggle('is-selected', isClone || key === selectedKey);
  button.classList.toggle('is-primary', isPrimary);
  button.classList.toggle('is-muted', !isClone && perOutputMuted(key));
  button.style.cssText = monitorLayoutStyle(output, bounds);
  button.title = outputDisplayLabel(output);
  button.addEventListener('click', () => selectDisplayForWallpaper(key));

  const previewSource = projectPreviewImageSource(displayPreviewProjectForOutput(output, outputs));
  if (previewSource) {
    const preview = document.createElement('span');
    preview.className = 'display-monitor-preview';
    const image = document.createElement('img');
    image.alt = '';
    image.decoding = 'async';
    image.src = previewSource;
    preview.append(image);
    button.append(preview);
  }

  const size = outputPixelSize(output);
  const label = document.createElement('span');
  label.className = 'display-monitor-label';
  label.textContent = `${size.width}x${size.height}, ${output?.displayName || `Display${index + 1}`}`;

  const badge = document.createElement('span');
  badge.className = 'display-monitor-badge';
  badge.textContent = isClone ? cloneDisplayBadge(output, outputs) : `${index + 1}`;

  button.append(label, badge, createDisplayActionMenu(output, outputs));
  return button;
}

function closeDisplayMenus() {
  displayActions?.close();
}

function renderDisplayModal() {
  if (!dom.displayCanvas)
    return;
  const outputs = sortedLiveOutputs();
  if (dom.displayModeSelect)
    setSelectValue(dom.displayModeSelect, multiDisplayMode());
  if (dom.displayRemoveWallpaperButton)
    dom.displayRemoveWallpaperButton.disabled = !activeProjectPath();
  updateScreenshotButton();
  dom.displayScreenshotStatus.textContent = '';
  dom.displayCanvas.classList.toggle('is-empty', outputs.length === 0);
  dom.displayEmpty?.classList.toggle('is-visible', outputs.length === 0);
  closeDisplayMenus();
  dom.displayCanvas.replaceChildren();
  if (outputs.length === 0)
    return;

  const bounds = outputBounds(outputs);
  const layout = document.createElement('div');
  layout.className = 'display-layout';
  layout.style.aspectRatio = `${bounds.aspect}`;
  for (const [index, output] of outputs.entries())
    layout.append(createDisplayMonitor(output, outputs, bounds, index));
  dom.displayCanvas.append(layout);
}

function openDisplayModal() {
  app.displayModalOpen = true;
  renderDisplayModal();
  dom.displayModal?.classList.add('is-open');
  dom.displayModal?.setAttribute('aria-hidden', 'false');
  dom.displayModalCloseButton?.focus();
}

function closeDisplayModal() {
  app.displayModalOpen = false;
  closeDisplayMenus();
  dom.displayModal?.classList.remove('is-open');
  dom.displayModal?.setAttribute('aria-hidden', 'true');
  dom.displayButton?.focus();
}

function activePerOutputEntry() {
  const key = outputDisplayKey(wallpaperTargetOutput());
  if (!key)
    return null;
  return perOutputEntryByKey(key);
}

function activeProjectPath() {
  const entry = activePerOutputEntry();
  return projectPathFromOutputEntry(entry);
}

function syncSelectedProjectFromState() {
  const displayKey = outputDisplayKey(wallpaperTargetOutput());
  const projectPath = projectPathFromOutputEntry(perOutputEntryByKey(displayKey));
  app.selectedProject = projectPath ? projectByPath(projectPath) : null;
  app.selectedOverrides = app.selectedProject
    ? storedOverridesForProject(displayKey, app.selectedProject)
    : {};
  updateActiveProjectCard(projectPath);
  playlists.updateStatus();
  renderInspector();
}

function isTruthy(value) {
  if (typeof value === 'boolean')
    return value;
  if (typeof value === 'number')
    return Math.abs(value) >= 0.0001;
  if (typeof value === 'string') {
    const normalized = value.trim().toLowerCase();
    return normalized !== '' && normalized !== '0' && normalized !== 'false';
  }
  return Boolean(value);
}

function parseExpressionNumber(value) {
  if (typeof value === 'number' && Number.isFinite(value))
    return value;
  if (typeof value !== 'string')
    return null;
  const trimmed = value.trim();
  if (!trimmed)
    return null;
  const parsed = Number.parseFloat(trimmed);
  return Number.isFinite(parsed) && `${parsed}` === `${Number(trimmed)}` ? parsed : null;
}

class SceneConditionParser {
  constructor(expression, readProperty) {
    this.expression = expression;
    this.readProperty = readProperty;
    this.index = 0;
  }

  parse() {
    const value = this.parseOr();
    this.skipWhitespace();
    return value !== undefined && this.index === this.expression.length ? isTruthy(value) : false;
  }

  parseOr() {
    let value = this.parseAnd();
    while (value !== undefined) {
      this.skipWhitespace();
      if (!this.consume('||'))
        break;
      const right = this.parseAnd();
      if (right === undefined)
        return undefined;
      value = isTruthy(value) || isTruthy(right);
    }
    return value;
  }

  parseAnd() {
    let value = this.parseComparison();
    while (value !== undefined) {
      this.skipWhitespace();
      if (!this.consume('&&'))
        break;
      const right = this.parseComparison();
      if (right === undefined)
        return undefined;
      value = isTruthy(value) && isTruthy(right);
    }
    return value;
  }

  parseComparison() {
    let value = this.parseUnary();
    if (value === undefined)
      return undefined;

    while (true) {
      this.skipWhitespace();
      const operator = this.consumeOperator(['===', '!==', '==', '!=', '<=', '>=', '<', '>']);
      if (!operator)
        break;

      const right = this.parseUnary();
      if (right === undefined)
        return undefined;

      if (operator === '===' || operator === '!==') {
        value = operator === '===' ? value === right : value !== right;
        continue;
      }
      if (operator === '==' || operator === '!=') {
        const equal = this.areEqual(value, right);
        value = operator === '==' ? equal : !equal;
        continue;
      }

      const leftNumber = parseExpressionNumber(value);
      const rightNumber = parseExpressionNumber(right);
      if (leftNumber === null || rightNumber === null)
        return undefined;

      if (operator === '<')
        value = leftNumber < rightNumber;
      else if (operator === '<=')
        value = leftNumber <= rightNumber;
      else if (operator === '>')
        value = leftNumber > rightNumber;
      else if (operator === '>=')
        value = leftNumber >= rightNumber;
    }
    return value;
  }

  parseUnary() {
    this.skipWhitespace();
    if (this.consume('!')) {
      const value = this.parseUnary();
      return value === undefined ? undefined : !isTruthy(value);
    }
    return this.parsePrimary();
  }

  parsePrimary() {
    this.skipWhitespace();
    if (this.consume('(')) {
      const value = this.parseOr();
      this.skipWhitespace();
      return this.consume(')') ? value : undefined;
    }

    const quoted = this.parseQuotedString();
    if (quoted !== undefined)
      return quoted;

    const identifier = this.parseIdentifier();
    if (identifier) {
      if (identifier === 'true')
        return true;
      if (identifier === 'false')
        return false;
      this.consume('.value');
      const value = this.readProperty(identifier);
      if (typeof value === 'string' && this.consume('.'))
        return this.parseTextOperation(value);
      return value;
    }

    return this.parseNumber();
  }

  parseTextOperation(value) {
    const operation = this.parseIdentifier();
    if (operation === 'length')
      return value.length;
    this.skipWhitespace();
    if (!this.consume('('))
      return undefined;
    const argument = this.parseOr();
    this.skipWhitespace();
    if (argument === undefined || !this.consume(')'))
      return undefined;
    switch (operation) {
    case 'startsWith': return value.startsWith(argument);
    case 'endsWith': return value.endsWith(argument);
    case 'includes': return value.includes(argument);
    case 'indexOf': return value.indexOf(argument);
    default: return undefined;
    }
  }

  parseQuotedString() {
    const quote = this.expression[this.index];
    if (quote !== '"' && quote !== '\'')
      return undefined;
    this.index++;
    let value = '';
    while (this.index < this.expression.length) {
      const current = this.expression[this.index++];
      if (current === quote)
        return value;
      if (current === '\\' && this.index < this.expression.length) {
        value += this.expression[this.index++];
        continue;
      }
      value += current;
    }
    return undefined;
  }

  parseIdentifier() {
    const match = this.expression.slice(this.index).match(/^[A-Za-z_][A-Za-z0-9_]*/);
    if (!match)
      return null;
    this.index += match[0].length;
    return match[0];
  }

  parseNumber() {
    const match = this.expression.slice(this.index).match(/^-?(?:\d+(?:\.\d*)?|\.\d+)/);
    if (!match)
      return undefined;
    this.index += match[0].length;
    const parsed = Number.parseFloat(match[0]);
    return Number.isFinite(parsed) ? parsed : undefined;
  }

  skipWhitespace() {
    while (this.index < this.expression.length && /\s/.test(this.expression[this.index]))
      this.index++;
  }

  consume(token) {
    if (!this.expression.startsWith(token, this.index))
      return false;
    this.index += token.length;
    return true;
  }

  consumeOperator(operators) {
    for (const operator of operators) {
      if (this.consume(operator))
        return operator;
    }
    return null;
  }

  areEqual(left, right) {
    const leftNumber = parseExpressionNumber(left);
    const rightNumber = parseExpressionNumber(right);
    if (leftNumber !== null && rightNumber !== null)
      return Math.abs(leftNumber - rightNumber) < 0.0001;
    if (typeof left === 'string' && typeof right === 'string')
      return left.trim() === right.trim();
    return isTruthy(left) === isTruthy(right);
  }
}

function createPropertyVisibility(project, overrides) {
  const properties = new Map(project.sceneProperties.map(property => [property.name, property]));
  const results = new Map();

  function readProperty(name) {
    const property = properties.get(name);
    // Web listeners receive all properties, including hidden controls. Scene
    // bindings instead disable a property when its own condition is false.
    if (!property || (project.type !== 'web' && !isVisible(property)))
      return undefined;
    return resolvePropertyValue(property, overrides);
  }

  function isVisible(property) {
    const condition = property.condition;
    if (!condition)
      return true;
    if (results.has(condition))
      return results.get(condition);

    // A group and its controls often share an expression. Evaluate it once per
    // edit, treating recursive references as disabled until evaluation finishes.
    results.set(condition, false);
    const visible = new SceneConditionParser(condition, readProperty).parse();
    results.set(condition, visible);
    return visible;
  }
  return isVisible;
}

function updateInspectorVisibility() {
  if (!app.selectedProject)
    return;
  const isVisible = createPropertyVisibility(app.selectedProject, app.selectedOverrides);
  for (const section of app.propertySections) {
    const groupVisible = !section.groupProperty || isVisible(section.groupProperty);
    let visibleRowCount = 0;

    for (const entry of section.rows) {
      const visible = groupVisible && isVisible(entry.property);
      entry.row.classList.toggle('is-hidden', !visible);
      if (visible && entry.conditionalOptions) {
        for (const {option, item} of entry.conditionalOptions)
          item.hidden = !isVisible(option);
      }
      if (visible)
        visibleRowCount++;
    }

    const sectionVisible = groupVisible && visibleRowCount > 0;
    section.element.classList.toggle('is-hidden', !sectionVisible);
    section.title?.classList.toggle('is-hidden', !sectionVisible);
  }
}

function colorComponents(value) {
  const parts = `${value ?? ''}`.split(/[ ,]+/).map(Number).filter(Number.isFinite);
  while (parts.length < 3)
    parts.push(0);
  return parts.map((component, index) => {
    if (component > 1)
      component /= 255;
    if (index < 3)
      return Math.max(0, Math.min(1, component));
    return Math.max(0, Math.min(1, component));
  });
}

function colorToHex(value) {
  const [r, g, b] = colorComponents(value);
  return `#${[r, g, b].map(component => Math.round(component * 255).toString(16).padStart(2, '0')).join('')}`;
}

function hexToColorString(hex, defaultValue) {
  const match = `${hex ?? ''}`.match(/^#?([0-9a-f]{6})$/i);
  if (!match)
    return normalizePropertyValue('color', defaultValue, '0 0 0');
  const raw = match[1];
  const components = [0, 2, 4].map(index => Number.parseInt(raw.slice(index, index + 2), 16) / 255);
  const defaultComponents = colorComponents(defaultValue);
  if (defaultComponents.length >= 4)
    components.push(defaultComponents[3]);
  return components.map(component => Number(component.toFixed(6))).join(' ');
}

function ownsWallpaperSelection(request, displayKey, project) {
  return request === app.selectionRequest && app.selectedProject?.path === project.path &&
    displayKey === outputDisplayKey(wallpaperTargetOutput());
}

function wallpaperPropertyPayload(edit) {
  const {displayKey, project, overrides} = edit;
  const properties = buildUserPropertyPayload(project, overrides);
  setStoredPayloadForProject(displayKey, project, properties);
  return {displayKey, projectPath: project.path, wallpaperId: project.path, projectType: project.type, properties};
}

async function sendWallpaperProperties(edit) {
  const isCurrent = () => app.pendingPropertyEdit === edit &&
    ownsWallpaperSelection(edit.request, edit.displayKey, edit.project);
  const payload = wallpaperPropertyPayload(edit);
  if (isCurrent())
    setLocalizedStatus('status.applyingProperties', 'working');
  try {
    await requestJson('/api/wallpaper/properties', {
      method: 'POST',
      body: JSON.stringify(payload),
    });
    if (isCurrent())
      setLocalizedStatus('status.propertiesApplied', 'ok');
  } catch (error) {
    if (isCurrent())
      setStatus(error.message, 'error', error.target ?? {projectPath: edit.project.path, displayKey: edit.displayKey});
  } finally {
    if (app.pendingPropertyEdit === edit)
      app.pendingPropertyEdit = null;
  }
}

function scheduleWallpaperPropertyUpdate() {
  if (!app.selectedProject)
    return;
  const displayKey = outputDisplayKey(wallpaperTargetOutput());
  if (app.propertyTimer) {
    window.clearTimeout(app.propertyTimer);
    if (app.pendingPropertyEdit.displayKey !== displayKey)
      sendWallpaperProperties(app.pendingPropertyEdit);
  }
  const edit = {
    displayKey, project: app.selectedProject, overrides: app.selectedOverrides, request: app.selectionRequest,
  };
  app.pendingPropertyEdit = edit;
  app.propertyTimer = window.setTimeout(() => {
    app.propertyTimer = 0;
    sendWallpaperProperties(edit);
  }, 140);
}

function updateProperty(property, rawValue) {
  const nextValue = normalizePropertyValue(property.type, rawValue, property.defaultValue);
  if (propertyValuesEqual(property.type, nextValue, property.defaultValue))
    delete app.selectedOverrides[property.name];
  else
    app.selectedOverrides[property.name] = nextValue;
  updateInspectorVisibility();
  scheduleWallpaperPropertyUpdate();
}

function createPropertyRow(property) {
  const row = document.createElement('div');
  const entry = {property, row};
  row.className = 'property-row';
  row.dataset.propertyName = property.name;

  if (property.type === 'text' || property.type === 'label') {
    row.classList.add('is-text');
    const note = createMarkupElement(property.text, property.name, 'property-text rich-markup', app.selectedProject);
    row.append(note);
    return entry;
  }

  const label = document.createElement('div');
  label.className = 'property-label';
  const title = createMarkupElement(property.text, property.name, 'property-name', app.selectedProject);
  label.append(title);

  const controlWrap = document.createElement('div');
  controlWrap.className = 'property-control';
  const currentValue = resolvePropertyValue(property, app.selectedOverrides);

  if (property.type === 'bool') {
    const control = document.createElement('input');
    control.type = 'checkbox';
    control.checked = Boolean(currentValue);
    control.addEventListener('change', () => updateProperty(property, control.checked));
    controlWrap.append(control);
  } else if (property.type === 'slider') {
    const control = document.createElement('input');
    control.type = 'range';
    const lower = Number.isFinite(property.min) ? property.min : 0;
    const upper = Number.isFinite(property.max) ? property.max : Math.max(lower + 1, Number(currentValue) || lower + 1);
    control.min = `${Math.min(lower, upper)}`;
    control.max = `${Math.max(lower, upper)}`;
    control.step = `${Number.isFinite(property.step) ? property.step : 0.1}`;
    control.value = `${currentValue}`;
    const output = document.createElement('span');
    output.className = 'value-output';
    output.textContent = `${Number(currentValue).toFixed(control.step.includes('.') ? 2 : 0)}`;
    control.addEventListener('input', () => {
      output.textContent = `${Number(control.value).toFixed(control.step.includes('.') ? 2 : 0)}`;
      updateProperty(property, Number.parseFloat(control.value));
    });
    controlWrap.append(control, output);
  } else if (property.type === 'combo') {
    const control = document.createElement('select');
    for (const option of property.options ?? []) {
      const item = document.createElement('option');
      item.value = option.value;
      item.textContent = stripMarkup(option.text, option.value);
      if (option.condition) {
        entry.conditionalOptions ??= [];
        entry.conditionalOptions.push({option, item});
      }
      control.append(item);
    }
    control.value = `${currentValue}`;
    control.addEventListener('change', () => updateProperty(property, control.value));
    controlWrap.append(control);
  } else if (property.type === 'color') {
    const control = document.createElement('input');
    control.type = 'color';
    control.value = colorToHex(currentValue);
    control.addEventListener('input', () => updateProperty(property, hexToColorString(control.value, property.defaultValue)));
    controlWrap.append(control);
  } else if (['textinput', 'file', 'directory', 'scenetexture'].includes(property.type)) {
    const control = document.createElement('input');
    control.type = 'text';
    control.value = `${currentValue ?? ''}`;
    control.spellcheck = false;
    control.addEventListener('input', () => updateProperty(property, control.value));
    controlWrap.append(control);
  } else {
    const note = document.createElement('div');
    note.className = 'property-note';
    note.textContent = t('property.unsupported');
    controlWrap.append(note);
  }

  row.append(label, controlWrap);
  return entry;
}

function updateInspectorPanelState() {
  const canOpen = Boolean(app.selectedProject);
  if (!canOpen)
    app.inspectorOpen = false;

  const isOpen = canOpen && app.inspectorOpen && !workshop.active;
  dom.browseLayout.classList.toggle('is-inspector-open', isOpen);
  dom.inspector.setAttribute('aria-hidden', String(!isOpen));

  if (!isOpen && !wideBrowseQuery.matches)
    dom.inspectorBackButton.style.display = 'none';
  else
    dom.inspectorBackButton.style.display = '';
}

function updateUpscaleStatus() {
  const labels = dom.inspectorProperties.querySelectorAll('.upscale-status');
  const project = app.selectedProject;
  if (!labels.length || !project)
    return;
  const displayKey = wallpaperTargetDisplayKey();
  const entry = app.state['renderer-upscaling']?.[displayKey];
  const saved = savedProjectsForDisplay(displayKey)[project.path];
  for (const label of labels) {
    const key = label.dataset.upscaleKey;
    const image = key === 'scene-image-upscale';
    const edit = app.playbackEdits.get(JSON.stringify([displayKey, project.path, key]));
    const mode = (edit ? edit.value : saved?.[key]) ?? app.global[key];
    const status = image ? entry?.image : entry?.video;
    // Each control only describes a delivered frame for the current
    // wallpaper and its own mode, including while a change is in flight.
    const current = mode && entry?.projectPath === project.path && status?.mode === mode;
    const text = current ? upscaleStatusText(status, image, t) : '';
    const row = label.closest('.property-row');
    const summary = current && (status.upscaled || status.restored || status.skipped) &&
      !status.error && !status.reduced && !text.includes('\n');
    const container = summary ? row.querySelector('.property-label') : row;
    if (label.parentElement !== container)
      container.append(label);
    label.classList.toggle('has-error', Boolean(current && status.error));
    if (label.textContent !== text)
      label.textContent = text;
  }
}

async function persistWallpaperOverride(displayKey, project, key, value) {
  let failure;
  try {
    const endpoint = key.endsWith('-upscale') ? '/api/wallpaper/upscale' : '/api/wallpaper/playback';
    await requestJson(endpoint, {
      method: 'POST',
      body: JSON.stringify({displayKey, projectPath: project.path, projectType: project.type, key, value}),
    });
  } catch (error) {
    if (error.message.startsWith('CONTROL_RENDERER_START_FAILED:'))
      failure = error;
    else if (!error.message.startsWith('CONTROL_SUPERSEDED:'))
      throw error;
    // SET_STATE saves settings before waiting for a frame. A newer edit can
    // interrupt the wait, or a renderer can fail to start. Reconcile just
    // this key so concurrent edits to other settings remain intact.
    const state = controlPayload(await requestJson('/api/state'));
    value = savedProjectsForDisplay(displayKey, state.global['per-output-projects'])[project.path]?.[key] ?? null;
  }

  const entry = perOutputEntryByKey(displayKey);
  const saved = savedProjectsForDisplay(displayKey);
  const updated = {...saved[project.path]};
  if (value === null)
    delete updated[key];
  else
    updated[key] = value;
  entry['saved-projects'] = {...saved, [project.path]: updated};
  delete entry.savedProjects;
  updateStateOutput();
  if (failure)
    throw failure;
}

function setPlaybackValue(row, value) {
  const editor = row.querySelector('.upscale-controls');
  if (editor) {
    upscaleViews.get(editor)(value);
  } else if (row.dataset.override === 'volume') {
    const slider = row.querySelector('input[type="range"]');
    slider.value = value ?? app.global.volume ?? 50;
    slider.style.setProperty('--volume-progress', slider.value + '%');
    row.querySelector('input[type="checkbox"]').checked = value == null;
    row.querySelector('output').textContent = slider.value + '%';
  } else {
    setSelectValue(row.querySelector('select'), value);
  }
}

async function saveWallpaperOverride(displayKey, project, key, value) {
  const id = JSON.stringify([displayKey, project.path, key]);
  const pending = app.playbackEdits.get(id);
  if (pending) {
    pending.value = value;
    pending.request = app.selectionRequest;
    return;
  }
  const edit = {value, request: app.selectionRequest};
  app.playbackEdits.set(id, edit);
  const target = {displayKey, projectPath: project.path};
  const current = () => ownsWallpaperSelection(edit.request, displayKey, project);
  setLocalizedStatus('status.applyingProperties', 'working');
  try {
    // Keep only the newest slider position while a write is pending. Even
    // if an intermediate write fails, the final position still needs saving.
    let sent;
    do {
      sent = edit.value;
      try {
        await persistWallpaperOverride(displayKey, project, key, sent);
      } catch (error) {
        if (sent === edit.value)
          throw error;
      }
    } while (sent !== edit.value);
    if (current()) {
      setLocalizedStatus('status.propertiesApplied', 'ok');
      if (key.endsWith('-upscale'))
        window.setTimeout(checkRendererStatus, 350);
    }
  } catch (error) {
    if (current())
      setStatus(error.message, 'error', error.target ?? target);
  } finally {
    app.playbackEdits.delete(id);
    if (sameWallpaper(target, app.inspectorTarget)) {
      const row = dom.playbackControls.querySelector(`[data-override="${key}"]`);
      if (row)
        setPlaybackValue(row, savedProjectsForDisplay(displayKey)[project.path]?.[key]);
      updateUpscaleStatus();
    }
  }
}

function appendVolumeControl(setting, label, wrapper, save) {
  const inherit = document.createElement('label');
  inherit.className = 'volume-inherit';
  const follow = document.createElement('input');
  follow.type = 'checkbox';
  inherit.append(follow, t('inspector.inherit'));
  const slider = document.createElement('input');
  slider.type = 'range';
  slider.min = setting.min;
  slider.max = setting.max;
  slider.step = setting.step;
  slider.setAttribute('aria-label', label.textContent);
  const output = document.createElement('output');
  output.className = 'value-output';
  slider.addEventListener('input', () => save(slider.valueAsNumber));
  follow.addEventListener('change', () => save(follow.checked ? null : slider.valueAsNumber));
  label.append(inherit);
  wrapper.append(slider, output);
}

function appendPlaybackSelect(setting, wrapper, inheritedValue, save) {
  const {key} = setting;
  const control = document.createElement('select');
  control.setAttribute('aria-label', settingName(setting));
  const options = settingOptions(setting);
  const selected = options.find(([value]) => value === String(inheritedValue));
  const inherited = (selected ?? options[0])[1];
  control.append(new Option(t('option.detail', {label: t('inspector.inherit'), detail: inherited}), ''));
  for (const [value, label] of options)
    control.append(new Option(label, value));
  control.addEventListener('change', () => {
    if (control.value === '')
      save(null);
    else
      save(key === 'mute' ? control.value === 'true' : Number(control.value));
  });
  wrapper.append(control);
}

function renderPlaybackControls() {
  const group = dom.playbackControls;
  group.replaceChildren();
  if (!app.inspectorTarget)
    return;
  const {displayKey} = app.inspectorTarget;
  const project = app.selectedProject;
  if (!displayKey) {
    group.textContent = t('display.empty');
    return;
  }
  const saved = savedProjectsForDisplay(displayKey)[project.path];
  const upscale = UPSCALE_SETTINGS.filter(setting => setting.key.startsWith(project.type + '-'));
  for (const setting of [...PLAYBACK_SETTINGS, ...upscale]) {
    const {key} = setting;
    if (setting === upscale[0]) {
      const heading = document.createElement('h3');
      heading.className = 'upscale-title';
      heading.textContent = t('upscale.title');
      group.append(heading);
    }
    const row = document.createElement('div');
    row.className = 'property-row';
    row.dataset.override = key;
    const name = document.createElement('div');
    name.className = 'property-label property-name';
    setSettingName(name, setting);
    const wrapper = document.createElement('div');
    wrapper.className = 'property-control';
    const save = value => {
      setPlaybackValue(row, value);
      saveWallpaperOverride(displayKey, project, key, value);
    };
    if (setting.type === 'upscale') {
      wrapper.append(createUpscaleControl(setting, name, value => {
        saveWallpaperOverride(displayKey, project, key, value);
        updateUpscaleStatus();
      }, true));
    } else if (key === 'volume') {
      appendVolumeControl(setting, name, wrapper, save);
    } else {
      // Older configurations can specify a default fit for the display.
      const displayFit = key === 'content-fit' ? perOutputEntryByKey(displayKey)[key] : null;
      appendPlaybackSelect(setting, wrapper, displayFit ?? app.global[key], save);
    }
    if (setting.type !== 'upscale')
      row.append(name);
    row.append(wrapper);
    const edit = app.playbackEdits.get(JSON.stringify([displayKey, project.path, key]));
    setPlaybackValue(row, edit ? edit.value : saved?.[key]);
    if (setting.type === 'upscale') {
      const status = document.createElement('span');
      status.className = 'upscale-status';
      status.dataset.upscaleKey = key;
      status.setAttribute('role', 'status');
      row.append(status);
    } else if (key === 'mute' && perOutputMuted(displayKey)) {
      const note = document.createElement('div');
      note.className = 'property-note';
      note.textContent = t('inspector.mutedDisplay');
      row.append(note);
    }
    group.append(row);
  }
  enhanceAllSelects(group);
  updateUpscaleStatus();
}

function renderInspector() {
  updateInspectorPanelState();
  dom.inspectorPreview.replaceChildren();
  dom.wallpaperControls.replaceChildren();
  app.propertySections = [];
  const target = app.inspectorOpen
    ? {displayKey: outputDisplayKey(wallpaperTargetOutput()), projectPath: app.selectedProject.path}
    : null;
  if (!sameWallpaper(target, app.inspectorTarget)) {
    for (const section of dom.inspectorProperties.querySelectorAll('details'))
      section.open = false;
    dom.inspectorProperties.scrollTop = 0;
    app.inspectorTarget = target;
  }
  renderPlaybackControls();
  if (!app.inspectorOpen)
    return;

  const project = app.selectedProject;
  dom.inspectorTitle.textContent = project.title || project.basename || t('inspector.wallpaper');
  dom.inspectorSubtitle.textContent = project.path;
  dom.inspectorType.textContent = formatType(project.type);
  if (project.previewPath) {
    const image = document.createElement('img');
    image.alt = '';
    image.src = projectPreviewImageSource(project);
    dom.inspectorPreview.append(image);
  }

  const properties = project.sceneProperties ?? [];
  if (properties.length === 0) {
    const empty = document.createElement('p');
    empty.className = 'property-note';
    empty.textContent = t('empty.noConfigurableProperties');
    dom.wallpaperControls.append(empty);
    return;
  }

  let currentGroup = document.createElement('section');
  currentGroup.className = 'property-group';
  dom.wallpaperControls.append(currentGroup);
  let currentSection = {
    groupProperty: null,
    element: currentGroup,
    title: null,
    rows: [],
  };
  app.propertySections.push(currentSection);

  for (const property of properties) {
    if (property.type === 'group') {
      currentGroup = document.createElement('section');
      currentGroup.className = 'property-group';
      const title = createMarkupElement(property.text, property.name, 'property-group-title rich-markup', project);
      currentGroup.append(title);
      dom.wallpaperControls.append(currentGroup);
      currentSection = {
        groupProperty: property,
        element: currentGroup,
        title,
        rows: [],
      };
      app.propertySections.push(currentSection);
      continue;
    }
    const entry = createPropertyRow(property);
    currentGroup.append(entry.row);
    currentSection.rows.push(entry);
  }
  updateInspectorVisibility();
  enhanceAllSelects(dom.wallpaperControls);
}

function scrollProjectCardIntoView(projectPath = activeProjectPath()) {
  app.projectCards.get(projectPath)?.scrollIntoView({block: 'nearest', inline: 'nearest'});
}

function closeInspectorAndRestoreProject() {
  const projectPath = app.selectedProject?.path ?? activeProjectPath();
  app.inspectorOpen = false;
  renderInspector();
  requestAnimationFrame(() => scrollProjectCardIntoView(projectPath));
}

function updateActiveProjectCard(projectPath = activeProjectPath()) {
  dom.projectGrid.querySelector('.project-card.is-active')?.classList.remove('is-active');
  app.projectCards.get(projectPath)?.classList.add('is-active');
}

async function selectProject(project, {openInspector = false} = {}) {
  const displayKey = outputDisplayKey(wallpaperTargetOutput());
  const request = ++app.selectionRequest;
  // An edit still in the debounce window belongs to the previous project.
  // Save it in the selection patch so a second state change cannot interrupt
  // the new renderer while it is preparing its first frame.
  let previousEdit;
  if (app.pendingPropertyEdit && app.pendingPropertyEdit.displayKey === displayKey) {
    window.clearTimeout(app.propertyTimer);
    app.propertyTimer = 0;
    previousEdit = wallpaperPropertyPayload(app.pendingPropertyEdit);
    app.pendingPropertyEdit = null;
  }

  app.selectedProject = project;
  app.selectedOverrides = storedOverridesForProject(displayKey, project);
  updateActiveProjectCard(project.path);
  if (openInspector)
    app.inspectorOpen = true;
  renderInspector();
  if (openInspector && !wideBrowseQuery.matches)
    dom.inspectorTitle.focus?.();

  const payload = buildUserPropertyPayload(project, app.selectedOverrides);
  setStoredPayloadForProject(displayKey, project, payload);
  setLocalizedStatus('status.selectingWallpaper', 'working');
  try {
    await sendWallpaperChange(request, '/api/wallpaper/select', {
      projectPath: project.path,
      wallpaperId: project.path,
      projectType: project.type,
      displayKey,
      properties: payload,
      previousEdit,
    });
    // A superseded load can fail after the next project's first frame.
    // Only the current request owns the selection status and settings.
    if (!ownsWallpaperSelection(request, displayKey, project))
      return;
    setLocalizedStatus('status.wallpaperSelected', 'ok');
    if (app.inspectorOpen)
      checkRendererStatus();
    populateSettings();
    if (!app.global['scene-assets-directory'])
      await refreshSceneAssets(app.assetRequest, false, false);
  } catch (error) {
    if (ownsWallpaperSelection(request, displayKey, project))
      setStatus(error.message, 'error', error.target ?? {projectPath: project.path, displayKey});
  }
}

async function openProjectSettings(project) {
  await selectProject(project, {openInspector: true});
  if (!wideBrowseQuery.matches)
    dom.inspector.scrollIntoView({block: 'start'});
}

function buildProjectSearchText(project) {
  return [
    project.title,
    project.basename,
    project.type,
    project.description,
    ...(project.tags ?? []),
  ].join(' ').toLowerCase();
}

function prepareProjects(projects = []) {
  const prepared = [];
  app.projectByPath = new Map();
  app.projectCards.clear();
  for (const project of projects) {
    const item = {...project};
    applyProjectMetadata(item, app.global['wallpaper-metadata']);
    item.searchText = buildProjectSearchText(item);
    prepared.push(item);
    app.projectByPath.set(item.path, item);
  }
  return prepared;
}

function projectByPath(path) {
  return app.projectByPath.get(path) ?? null;
}

function renderFilterGroup(title, group, values, state) {
  const details = document.createElement('details');
  details.className = 'filter-group';

  const summary = document.createElement('summary');
  summary.textContent = title;
  const options = document.createElement('div');
  options.className = 'filter-options';

  for (const value of values) {
    const label = document.createElement('label');
    const control = document.createElement('input');
    control.type = 'checkbox';
    control.dataset.filterGroup = group;
    control.dataset.filterValue = value;
    control.checked = state[group]?.[value] !== false;
    label.append(control, document.createTextNode(formatFilterValue(group, value)));
    options.append(label);
  }

  details.append(summary, options);
  return details;
}

function renderDynamicFilters() {
  app.browserFilterState = normalizeBrowserFilterState(app.browserFilterState, app.projects);
  const state = app.browserFilterState;
  dom.dynamicFilters.replaceChildren(
    renderFilterGroup(t('filter.contentRating'), 'contentrating', contentRatings, state),
    renderFilterGroup(t('filter.tags'), 'tags', availableProjectTags(app.projects), state),
  );
}

function syncBrowserControlsFromState() {
  const sortKey = browserSortKeys.has(app.global['project-browser-sort-key'])
    ? app.global['project-browser-sort-key']
    : 'name';
  setSelectValue(dom.projectSort, sortKey);

  app.browserFilterState = normalizeBrowserFilterState(
    app.global['project-browser-filter-state'],
    app.projects,
  );
  dom.favoritesToggle.setAttribute('aria-pressed', String(app.browserFilterState.favoritesOnly));
  for (const control of dom.typeFilters)
    control.checked = app.browserFilterState.type[control.value] !== false;
  renderDynamicFilters();
}

function visibleProjects() {
  const query = dom.projectSearch.value.trim().toLowerCase();
  const filterState = app.browserFilterState ?? normalizeBrowserFilterState(app.browserFilterState, app.projects);
  const projects = app.projects.filter(project => {
    if (filterState.favoritesOnly && !project.favorite)
      return false;
    if (!filterState.type[project.type])
      return false;
    if (filterState.contentrating[project.contentrating ?? 'Everyone'] === false)
      return false;
    if (projectFilterTags(project).some(tag => filterState.tags[tag] === false))
      return false;
    if (query && !(project.searchText ?? buildProjectSearchText(project)).includes(query))
      return false;
    return true;
  });

  switch (dom.projectSort.value) {
  case 'updated-time':
    projects.sort((left, right) => (right.updatedTime ?? 0) - (left.updatedTime ?? 0) || `${left.title}`.localeCompare(`${right.title}`));
    break;
  case 'type':
    projects.sort((left, right) => `${left.type}`.localeCompare(`${right.type}`) || `${left.title}`.localeCompare(`${right.title}`));
    break;
  case 'name':
  default:
    projects.sort((left, right) => `${left.title || left.basename}`.localeCompare(`${right.title || right.basename}`));
    break;
  }
  return projects;
}

// Native lazy loading can fetch several screens of previews. Keep about
// one extra row ready in both the scrolling grid and the mobile page.
const previewRowHeight = 280;
const previewMargin = `${previewRowHeight}px 0px`;
const previewObserver = new IntersectionObserver(entries => {
  for (const {target, isIntersecting} of entries) {
    if (!isIntersecting)
      continue;
    previewObserver.unobserve(target);
    loadPreview(target);
  }
}, {rootMargin: previewMargin, scrollMargin: previewMargin});

function loadPreview(image) {
  image.src = image.dataset.src;
  delete image.dataset.src;
}

function scheduleCardPreview(card, index, initialPreviews) {
  const image = card.querySelector('img[data-src]');
  if (!image)
    return;
  if (index >= initialPreviews && 'scrollMargin' in previewObserver) {
    previewObserver.observe(image);
    return;
  }
  image.loading = index < initialPreviews ? 'eager' : 'lazy';
  image.fetchPriority = index < 12 ? 'high' : 'low';
  loadPreview(image);
}

let previewImage = null;
let previewTimer = 0;

function gifPosterUrl(src) {
  return `${src}&poster=1`;
}

function setAnimatedPreview(image) {
  if (image === previewImage)
    return;
  if (previewTimer) {
    window.clearTimeout(previewTimer);
    previewTimer = 0;
  } else if (previewImage) {
    previewImage.src = gifPosterUrl(previewImage.dataset.animation);
  }
  previewImage = image;
  if (image) {
    // Scrolling or moving across the grid should not fetch every GIF along the way.
    previewTimer = window.setTimeout(() => {
      previewTimer = 0;
      image.src = image.dataset.animation;
    }, 160);
  }
}

function handlePreviewInteraction(event) {
  if (event.pointerType === 'touch' ||
      (event.type === 'focusin' && !event.target.matches(':focus-visible')))
    return;
  const card = event.target.closest('.project-card');
  if (!card || card.contains(event.relatedTarget))
    return;
  if (event.type === 'pointerover' || event.type === 'focusin')
    setAnimatedPreview(card.querySelector('img[data-animation]'));
  else if (card.contains(previewImage))
    setAnimatedPreview(null);
}

function createProjectCard(project) {
  const card = document.createElement('article');
  card.className = 'project-card';
  card.dataset.projectPath = project.path;
  card.dataset.configId = project.configId;
  card.title = project.path;

  const selectButton = document.createElement('button');
  selectButton.type = 'button';
  selectButton.className = 'project-select-button';

  const thumb = document.createElement('div');
  thumb.className = 'project-thumb';
  if (project.previewPath) {
    const image = document.createElement('img');
    image.draggable = false;
    image.alt = '';
    image.decoding = 'async';
    const src = projectPreviewImageSource(project);
    if (/\.gif$/i.test(project.previewPath)) {
      image.dataset.animation = src;
      image.dataset.src = gifPosterUrl(src);
    } else {
      image.dataset.src = src;
    }
    thumb.append(image);
  } else {
    const fallback = document.createElement('div');
    fallback.className = 'project-thumb-fallback';
    fallback.textContent = formatType(project.type);
    thumb.append(fallback);
  }

  const meta = document.createElement('div');
  meta.className = 'project-meta';
  const title = document.createElement('div');
  title.className = 'project-title';
  title.textContent = project.title || project.basename || t('project.untitled');
  const subtitle = document.createElement('div');
  subtitle.className = 'project-subtitle';
  subtitle.textContent = t('project.subtitle', {
    type: formatType(project.type),
    detail: formatProjectDetail(project),
  });
  meta.append(title, subtitle);

  const settingsButton = document.createElement('button');
  settingsButton.type = 'button';
  settingsButton.className = 'project-action project-settings-button';
  settingsButton.title = t('action.openWallpaperSettings');
  settingsButton.setAttribute('aria-label', t('action.openWallpaperSettings'));
  settingsButton.innerHTML = `
    <svg class="icon" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M12 15.5a3.5 3.5 0 1 0 0-7 3.5 3.5 0 0 0 0 7Z"></path>
      <path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.6 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06A2 2 0 1 1 7.04 4.3l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51h.08a1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9c.22.62.8 1 1.51 1H21a2 2 0 1 1 0 4h-.09c-.7 0-1.29.38-1.51 1Z"></path>
    </svg>
  `;

  selectButton.draggable = true;
  selectButton.setAttribute('aria-keyshortcuts', 'Shift+F10');
  selectButton.append(thumb, meta);
  card.append(selectButton, ...projectActions(project, t), settingsButton);
  return card;
}

function cancelProjectRender() {
  setAnimatedPreview(null);
  cancelIdleWork(app.projectRenderHandle);
  app.projectRenderHandle = null;
  previewObserver.disconnect();
}

function playlistSettingsChanged(settings = {}) {
  for (const [key, value] of Object.entries(settings)) {
    const entry = app.settingControls.get(key);
    if (entry) {
      window.clearTimeout(app.configTimers.get(key));
      app.configTimers.delete(key);
      applySettingControlValue(entry.definition, value);
    }
  }
  updateStateOutput();
  updatePlaylistStatus({
    ...app.state.playlist, active: {}, failed: false, scanning: Boolean(app.global['change-wallpaper']),
  });
}

function updatePlaylistStatus(status) {
  app.state.playlist = status;
  playlists.updateStatus(status);
  window.clearTimeout(app.playlistTimer);
  if (status?.scanning)
    app.playlistTimer = window.setTimeout(checkRendererStatus, 1000);
}

function metadataChanged(configId) {
  const focused = document.activeElement.closest('.project-card');
  const focusMenu = document.activeElement.classList.contains('project-more');
  let tagsChanged = false;
  for (const project of app.projects) {
    if (project.configId !== configId)
      continue;
    const previous = project.customTags;
    applyProjectMetadata(project, app.global['wallpaper-metadata']);
    tagsChanged ||= JSON.stringify(previous) !== JSON.stringify(project.customTags);
    project.searchText = buildProjectSearchText(project);
    const card = app.projectCards.get(project.path);
    if (card) {
      const [heart] = projectActions(project, t);
      card.querySelector('.project-favorite').replaceWith(heart);
      card.querySelector('.project-subtitle').textContent = t('project.subtitle', {
        type: formatType(project.type), detail: formatProjectDetail(project),
      });
    }
  }
  if (tagsChanged)
    renderDynamicFilters();
  if (tagsChanged || app.browserFilterState?.favoritesOnly)
    renderProjects();
  if (focused) {
    const card = app.projectCards.get(focused.dataset.projectPath);
    const control = card?.querySelector(focusMenu ? '.project-more' : '.project-favorite');
    (control ?? dom.favoritesToggle).focus({preventScroll: true});
  }
  playlists.render();
  playlistSettingsChanged();
}

async function syncPlaylistStatus(status, selection) {
  if (app.state.playlist?.serial !== status.serial) {
    // A full snapshot can contain thousands of saved properties. Only read it
    // after an actual switch and defer while a debounced edit owns the panel.
    const busy = () => selection !== app.selectionRequest || app.pendingPropertyEdit || app.playbackEdits.size;
    if (busy())
      return;
    const state = controlPayload(await requestJson('/api/state'));
    if (busy())
      return;
    const previous = activeProjectPath();
    app.global['per-output-projects'] = state.global['per-output-projects'];
    app.state.outputs = state.outputs;
    status = state.playlist;
    const path = activeProjectPath();
    if (path && !projectByPath(path))
      await refreshProjects();
    else if (path !== previous)
      syncSelectedProjectFromState();
    renderDisplayModal();
    updateStateOutput();
  }
  updatePlaylistStatus(status);
}

async function nextWallpaper() {
  const displayKey = wallpaperTargetDisplayKey();
  if (!displayKey)
    return;
  if (app.propertyTimer) {
    window.clearTimeout(app.propertyTimer);
    app.propertyTimer = 0;
    await sendWallpaperProperties(app.pendingPropertyEdit);
  }
  const request = ++app.selectionRequest;
  setLocalizedStatus('status.selectingWallpaper', 'working');
  try {
    await sendWallpaperChange(request, '/api/control', {action: 'nextWallpaper', displayKey});
    if (request === app.selectionRequest)
      setLocalizedStatus('status.wallpaperSelected', 'ok');
  } catch (error) {
    if (request === app.selectionRequest)
      setStatus(error.message, 'error', error.target);
  } finally {
    if (request === app.selectionRequest)
      await checkRendererStatus();
  }
}

function appendProjectRenderBatch(projects, previousCards, startIndex, startedAt, deadline = null) {
  /*
   * Large Workshop libraries can contain hundreds or thousands of projects. A
   * single synchronous render makes the browser parse metadata, create images,
   * attach listeners, and recalculate layout in one long task. Build the first
   * screen immediately, then let idle slices fill the rest so opening the WebUI
   * remains responsive while the visual design stays unchanged.
   */
  const fragment = document.createDocumentFragment();
  // Let the browser start the first screen before the observer's first callback.
  const initialPreviews = wideBrowseQuery.matches ? 8 * Math.ceil(innerHeight / previewRowHeight) : 12;
  const activePath = app.selectedProject?.path;
  let index = startIndex;
  let rendered = 0;
  const hasIdleBudget = () =>
    deadline && !deadline.didTimeout && typeof deadline.timeRemaining === 'function' && deadline.timeRemaining() > 4;

  while (index < projects.length) {
    const project = projects[index];
    const card = previousCards.get(project.path) ?? createProjectCard(project);
    card.classList.toggle('is-active', activePath === project.path);
    playlists.syncCard(card, project);
    scheduleCardPreview(card, index, initialPreviews);
    app.projectCards.set(project.path, card);
    fragment.append(card);
    index++;
    rendered++;
    if (rendered >= projectRenderBatchSize && !hasIdleBudget())
      break;
  }

  dom.projectGrid.append(fragment);

  if (index >= projects.length) {
    app.projectRenderHandle = null;
    logSlowWork('project grid render', startedAt, {count: projects.length});
    return;
  }

  app.projectRenderHandle = scheduleIdleWork(nextDeadline =>
    appendProjectRenderBatch(projects, previousCards, index, startedAt, nextDeadline));
}

function renderProjects() {
  cancelProjectRender();
  const startedAt = performance.now();
  const projects = visibleProjects();
  // Retain matching cards through this render only. Filtered-out previews can
  // be released as soon as the last batch finishes.
  const previousCards = app.projectCards;
  app.projectCards = new Map();
  dom.projectGrid.replaceChildren();
  dom.projectCount.textContent = formatWallpaperCount(projects.length);
  dom.projectEmpty.classList.toggle('is-visible', projects.length === 0);
  if (projects.length === 0) {
    const noFavorites = app.browserFilterState?.favoritesOnly && !app.projects.some(project => project.favorite);
    dom.projectEmpty.textContent = app.projects.length ? t(noFavorites ? 'playlist.noFavorites' : 'empty.noMatches')
      : t(library.sources.length ? 'empty.noProjects' : 'empty.setLibrary');
    return;
  }

  appendProjectRenderBatch(projects, previousCards, 0, startedAt);
}

function handleProjectGridClick(event) {
  const target = event.target instanceof Element ? event.target : null;
  if (!target)
    return;
  const card = target.closest('.project-card');
  if (!card || !dom.projectGrid.contains(card))
    return;
  const project = projectByPath(card.dataset.projectPath);
  if (!project)
    return;
  if (target.closest('.project-favorite')) {
    playlists.toggleFavorite(project);
    return;
  }
  if (target.closest('.project-queue')) {
    playlists.toggle(project);
    return;
  }
  if (target.closest('.project-more')) {
    playlists.menu(event, project, target.closest('button'));
    return;
  }
  if (target.closest('.project-settings-button')) {
    event.stopPropagation();
    openProjectSettings(project);
    return;
  }
  if (target.closest('.project-select-button'))
    selectProject(project);
}

async function refreshState({projects = false} = {}) {
  setLocalizedStatus('status.connecting', 'working');
  const selection = app.settledSelectionRequest;
  const libraryRequest = app.projectRequest;
  try {
    const response = await requestJson('/api/state');
    app.environment = response.environment ?? {};
    app.state = controlPayload(response);
    app.global = app.state.global ?? {};
    ++app.assetRequest;
    if (libraryRequest === app.projectRequest)
      library.sync(response);
    updateStateOutput();
    populateSettings();
    syncSceneAssets(app.state, selection, true);
    if (!dom.gpuWarning.hidden)
      showIssue(dom.gpuWarning.textContent);
    renderDisplayModal();
    if (!projects && app.projects.length > 0) {
      app.projects = prepareProjects(app.projects);
      syncBrowserControlsFromState();
      syncSelectedProjectFromState();
      playlists.render();
      renderProjects();
    }
    setLocalizedStatus('status.connected', 'ok');
    if (projects)
      await refreshProjects();
  } catch (error) {
    setStatus(error.message, 'error');
    app.state = {error: error.message};
    updateStateOutput();
  }
}

async function refreshProjects({syncSources = false} = {}) {
  const request = ++app.projectRequest;
  setLocalizedStatus('status.loadingWallpapers', 'working');
  try {
    if (syncSources) {
      // A saved edit is visible even if scanning its projects takes a long
      // time or fails. Leave unrelated settings and pending edits alone.
      const assets = ++app.assetRequest;
      const selection = app.settledSelectionRequest;
      const snapshot = await requestJson('/api/state');
      if (request !== app.projectRequest)
        return;
      const state = controlPayload(snapshot);
      app.global['wallpaper-sources'] = state.global['wallpaper-sources'];
      app.global['change-wallpaper-directory-path'] = state.global['change-wallpaper-directory-path'];
      library.sync(snapshot);
      if (assets === app.assetRequest)
        syncSceneAssets(state, selection, false);
      updateStateOutput();
    }
    const response = await requestJson('/api/projects?includeState=0');
    // A scan of a large library may finish after a later add or removal.
    if (request !== app.projectRequest)
      return;
    library.sync(response);
    app.projects = prepareProjects(response.projects ?? []);
    workshop.libraryChanged();
    if (dom.errorDialog.open)
      renderErrorReports();
    syncSelectedProjectFromState();
    syncBrowserControlsFromState();
    playlists.render();
    updateStateOutput();
    renderProjects();
    renderDisplayModal();
    setLocalizedStatus('status.loadedWallpapers', 'ok', {count: app.projects.length});
  } catch (error) {
    if (request !== app.projectRequest)
      return;
    setStatus(error.message, 'error');
    app.projects = prepareProjects([]);
    playlists.render();
    workshop.libraryChanged();
    syncSelectedProjectFromState();
    renderProjects();
  }
}

function showView(viewId, settingsPage) {
  for (const view of dom.views)
    view.classList.toggle('is-active', view.id === viewId);
  const isSettings = viewId === 'settingsView';
  document.querySelector('.topbar').classList.toggle('is-settings', isSettings);
  dom.settingsBackButton.style.display = isSettings ? '' : 'none';
  dom.settingsButton.style.display = isSettings ? 'none' : '';
  if (dom.displayButton)
    dom.displayButton.style.display = isSettings ? 'none' : '';
  if (isSettings) {
    if (settingsPage)
      showSettingsPage(settingsPage);
    checkRendererStatus();
  }
}

function refreshLocalizedUi() {
  localizeStaticDocument();
  workshop.localize();
  library.render();
  playlists.render();
  showAssetDirectory(app.state);
  renderGpuWarning();
  syncSelect(dom.projectSort);
  syncSelect(dom.settingsCategory);
  if (dom.languageSelect)
    setSelectValue(dom.languageSelect, app.locale);
  renderThemeButton();
  updateSettingTexts();
  if (app.statusLocalization) {
    const {key, state, replacements} = app.statusLocalization;
    setLocalizedStatus(key, state, replacements);
  }
  renderDynamicFilters();
  app.projectCards.clear();
  renderProjects();
  renderInspector();
  renderDisplayModal();
}

function setLocale(locale, {persist = true} = {}) {
  app.locale = normalizeLocale(locale);
  if (persist)
    window.localStorage.setItem(localeStorageKey, app.locale);
  refreshLocalizedUi();
}

function installEventHandlers() {
  dom.inspectorReport.addEventListener('click', () => openWallpaperReport(app.selectedProject));
  dom.reportDialog.addEventListener('input', updateReportDraft);
  dom.reportDialog.addEventListener('close', clearReportDraft);
  dom.reportClose.addEventListener('click', () => dom.reportDialog.close());
  dom.reportCopy.addEventListener('click', copyReport);
  dom.sceneAssetsChoose.addEventListener('click', chooseAssetsDirectory);
  dom.sceneAssetsApply.addEventListener('click', () => applyAssetsDirectory());
  dom.sceneAssetsAuto.addEventListener('click', () => applyAssetsDirectory(true));
  dom.sceneAssetsDirectory.addEventListener('keydown', event => {
    if (event.key === 'Enter' && !event.isComposing) {
      event.preventDefault();
      applyAssetsDirectory();
    }
  });
  dom.errorSettings.addEventListener('click', () => {
    dom.errorDialog.close();
    if (app.displayModalOpen)
      closeDisplayModal();
    showView('settingsView', 'scene');
    dom.sceneAssetsDirectory.focus();
    dom.sceneAssetsDirectory.scrollIntoView({block: 'center'});
  });
  document.addEventListener('visibilitychange', checkRendererStatus);
  window.setInterval(checkRendererStatus, 5000);
  dom.themeButton?.addEventListener('click', cycleThemeMode);
  dom.languageSelect?.addEventListener('change', () => setLocale(dom.languageSelect.value));
  systemThemeQuery.addEventListener('change', () => {
    if (app.themeMode === 'system')
      applyThemeMode('system', {persist: false});
  });
  dom.resetDefaultsButton?.addEventListener('click', resetAllDefaults);
  dom.settingsButton?.addEventListener('click', () => showView('settingsView'));
  dom.settingsBackButton?.addEventListener('click', () => showView('browseView'));
  dom.displayButton?.addEventListener('click', openDisplayModal);
  dom.displayModalCloseButton?.addEventListener('click', closeDisplayModal);
  dom.displayModeSelect?.addEventListener('change', () => setDisplayMode(dom.displayModeSelect.value));
  dom.displayChangeWallpaperButton?.addEventListener('click', () => {
    closeDisplayModal();
    showView('browseView');
    dom.projectGrid?.focus?.();
  });
  dom.displayRemoveWallpaperButton?.addEventListener('click', removeWallpaperForCurrentDisplay);
  dom.displayScreenshotButton.addEventListener('click', downloadWallpaperScreenshot);
  dom.displayModal?.addEventListener('click', event => {
    if (event.target === dom.displayModal)
      closeDisplayModal();
  });
  dom.refreshButton.addEventListener('click', () => {
    if (workshop.active && document.querySelector('#browseView').classList.contains('is-active'))
      workshop.refresh();
    refreshState({projects: true});
  });
  dom.inspectorBackButton.addEventListener('click', closeInspectorAndRestoreProject);
  dom.projectGrid.addEventListener('click', handleProjectGridClick);
  dom.projectGrid.addEventListener('dragstart', event => {
    const card = event.target.closest('.project-card');
    const project = card && projectByPath(card.dataset.projectPath);
    if (project)
      playlists.dragCard(event, project);
  });
  dom.projectGrid.addEventListener('contextmenu', event => {
    const card = event.target.closest('.project-card');
    const project = card && projectByPath(card.dataset.projectPath);
    if (project)
      playlists.menu(event, project, card.querySelector('.project-select-button'));
  });
  dom.favoritesToggle.addEventListener('click', () => {
    dom.favoritesToggle.setAttribute('aria-pressed', String(!app.browserFilterState?.favoritesOnly));
    persistBrowserFilterState();
    renderProjects();
  });
  for (const type of ['pointerover', 'pointerout', 'focusin', 'focusout'])
    dom.projectGrid.addEventListener(type, handlePreviewInteraction);
  dom.stateDetails?.addEventListener('toggle', scheduleStateOutputRender);
  wideBrowseQuery.addEventListener('change', updateInspectorPanelState);
  let searchRenderTimer = 0;
  dom.projectSearch.addEventListener('input', () => {
    window.clearTimeout(searchRenderTimer);
    // Empty queries reset immediately; typing is debounced so each keystroke
    // doesn't filter+sort the whole library and rebuild the grid.
    if (!dom.projectSearch.value.trim()) {
      renderProjects();
      return;
    }
    searchRenderTimer = window.setTimeout(renderProjects, 160);
  });
  dom.projectSort.addEventListener('change', () => {
    renderProjects();
    persistBrowserSortKey();
  });
  dom.typeFilters.forEach(filter => filter.addEventListener('change', () => {
    app.browserFilterState = browserFilterFromControls();
    renderProjects();
    persistBrowserFilterState();
  }));
  dom.dynamicFilters.addEventListener('change', event => {
    if (!(event.target instanceof HTMLInputElement))
      return;
    app.browserFilterState = browserFilterFromControls();
    renderProjects();
    persistBrowserFilterState();
  });
  const filters = createPopup(dom.filterDropdownButton, dom.filterDropdown, {end: true});
  dom.filterDropdownButton.addEventListener('click', filters.toggle);
  document.addEventListener('keydown', event => {
    if (event.key === 'Escape' && app.displayModalOpen && !dom.errorDialog.open && !dom.reportDialog.open)
      closeDisplayModal();
  });
  dom.settingsForm.addEventListener('submit', event => event.preventDefault());
}

const library = createWallpaperLibrary(dom.library, {
  t, requestJson, setStatus, setLocalizedStatus, refreshProjects,
});

const playlists = createSmartPlaylists({
  t, requestJson, setStatus, setLocalizedStatus, metadataChanged,
  config: () => app.global,
  cards: () => app.projectCards,
  select: selectProject,
  report: openWallpaperReport,
  settings: openProjectSettings,
  projects: () => app.projects,
  ratings: () => app.browserFilterState?.contentrating,
  displays: liveOutputOptions,
  target: () => outputDisplayKey(wallpaperTargetOutput()),
  currentPath: activeProjectPath,
  preview: project => gifPosterUrl(projectPreviewImageSource(project)),
  openSettings: () => showView('settingsView', 'library'),
  rulesChanged: playlistSettingsChanged,
  next: nextWallpaper,
});

const workshop = createWorkshop({
  t, requestJson, refreshProjects, selectProject,
  projects: () => app.projects,
  sources: () => library.sources,
  openLibrary() {
    showView('settingsView', 'library');
    dom.library.scrollIntoView({block: 'start'});
    library.openMenu();
  },
  updateInspector: updateInspectorPanelState,
  syncSelect,
});

app.locale = detectInitialLocale();
app.themeMode = detectInitialThemeMode();
applyThemeMode(app.themeMode, {persist: false});
setLocalizedStatus('status.disconnected', 'neutral');
localizeStaticDocument();
if (dom.languageSelect)
  dom.languageSelect.value = app.locale;
buildSettings();
enhanceAllSelects();
installEventHandlers();
refreshLocalizedUi();
refreshState({projects: true});

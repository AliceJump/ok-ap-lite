# 生成地图组件素材

开发者可从上游公开的地图导出物重新生成目录，也可用已导出的普通 JSON 表和 PNG/JPEG 纹理从头制图。工具使用 Python 3.10 及以上版本和 Pillow，输出可直接交给组件打包脚本。[制图工具](../tools/extract_maps.py) · [组件打包脚本](../scripts/prepare_map_assets.py) · [上游公开地图](https://github.com/longer-sausage/ok-ap/tree/10da24a4fef70eb3fb0861b6f414064fdec557db/assets/map)

```powershell
python tools/extract_maps.py --source assets/map --output build/map-export --verify-overlay build/map-check
python tools/extract_maps.py --source assets/map --output build/map-ja --lang jp --area-ids 100000 701001
python scripts/prepare_map_assets.py --source build/map-export
```

公开地图输入包含数字区域目录中的 `map.json` 和 `reference.jpg`。也可以直接传一个区域目录或一份 `map.json`。这条路径复用已发布的 JPEG，按世界坐标复核每个标记与出生点；原始像素比公开的四位小数世界坐标更精确时，会保留已验证的原始值。当前公开数据包含新芽山谷、弗利斯城邦、夏露露村、家园，共 44 个点位。

## 从普通表和纹理制图

把各表以 JSON 数组分别存为 `tables/world_area.json`、`tables/world_city.json` 等文件，也可以合并到一份 `tables.json`。单表还支持 `{"rows": [...]}`，合并文件支持 `{"language": "chs", "tables": {...}}`。下面是一份最小的合并文件，配套图像位于 `textures/field.png`。

```json
{
  "world_city": [{"id": 1, "type": 1, "artScene": "field"}],
  "world_area": [{"id": 11, "sceneId": 1, "name": {"chs": "山谷", "jp": "谷"}, "areaMap": "field.png", "sceneSize": [800, 800], "mapOffset": [0, 0], "mapRotation": 0}],
  "world_filter": [{"id": 2, "name": {"chs": "节点", "jp": "ノード"}}],
  "world_filter_mark": [{"id": 101, "name": {"chs": "入口", "jp": "入口"}, "markType": 2, "worldId": 1, "worldmapId": 10, "posId": 20}],
  "worldmap_1": [{"id": 10, "position": [25, 0, 10]}],
  "world_borthpos": [{"id": 20, "cityId": 1, "borthPoint": [24, 0, 10]}]
}
```

```powershell
python tools/extract_maps.py --source D:/map-input/tables.json --textures D:/map-input/textures --output build/map-export --lang jp
```

- `cellInfo` 使用 `行数|列数|瓦片边长` 或三个整数的数组。瓦片路径为 `textures/UI/Texture/MiniMap/<区域>/tex_miniMap_<区域>_<行>_<列>.png`，也支持直接从 `textures/<区域>/` 读取，行和列从 0 开始。工具一次解码一张瓦片，透明区域叠在灰度值 55 的底色上，生成最长边 1536 像素的灰度 JPEG。
- 地图宽高取整张纹理或瓦片网格的实际尺寸。`mapOffset`、`mapRotation` 和 `sceneSize` 用于将水平世界坐标 X/Z 投影到原图像素，坐标原点位于左上。跨图传送保留目标场景与出生世界坐标。家园路牌通过相互列出的目的地和本场景出生点定位。
- 默认导出有名称的可玩主区域，并在共享整图纹理的镜像场景中优先选点位较多的区域。`--area-ids` 可点名选区。源表的 `--include-all-areas` 会纳入室内和次级区域，`--include-hidden` 会纳入带条件显示标记的传送点。
- 区域与点位名称支持本地化字典及纯文本。如果整套纯文本源表使用日语，可在合并文件写 `"language": "jp"`。归档也可配套 `lang/map_names.json` 和 `lang/map_ui.json`，或用 `--languages` 指定其目录。切换中日名称时，原始区域 ID 和点位 ID 可继续用于选择目标。

每个区域输出一份 `map.json` 和 `reference.jpg`，另有组件所需的 `lang/`。可在同一输出目录分批生成多个区域。使用 `--verify-overlay` 时，`verify_<区域>.png` 会按原图与参考图的比例标出点位，便于核对坐标。

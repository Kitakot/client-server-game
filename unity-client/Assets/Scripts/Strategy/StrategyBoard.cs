using Newtonsoft.Json.Linq;
using UnityEngine;
using UnityEngine.UIElements;

public sealed class StrategyBoard : MonoBehaviour
{
    [SerializeField] Camera boardCamera = null;
    [SerializeField] GameObject tilePrefab = null;
    [SerializeField] Material[] factions = new Material[5];

    readonly Transform[] tiles = new Transform[49];
    readonly string[] previous = new string[49];
    public RenderTexture Texture => boardCamera.targetTexture;

    void Awake()
    {
        for (int i = 0; i < tiles.Length; i++)
        {
            Transform tile = Instantiate(tilePrefab, transform).transform;
            tile.name = $"Cell_{i:00}";
            tile.localPosition = new Vector3(i % 7 - 3, 0, 3 - i / 7);
            tiles[i] = tile;
        }
        Clear();
    }

    public void Clear()
    {
        for (int i = 0; i < tiles.Length; i++)
        {
            previous[i] = null;
            tiles[i].gameObject.SetActive(false);
        }
    }

    public int Pick(Image image, Vector2 local)
    {
        Rect rect = image.contentRect;
        if (!rect.Contains(local)) return -1;
        var point = new Vector3((local.x - rect.xMin) / rect.width,
            1f - (local.y - rect.yMin) / rect.height, 0);
        Ray ray = boardCamera.ViewportPointToRay(point);
        if (!Physics.Raycast(ray, out RaycastHit hit, 50f)) return -1;
        Transform tile = hit.transform;
        return tile.parent == transform ? System.Array.IndexOf(tiles, tile) : -1;
    }

    public void Render(string board, JArray[] units, int target, int actor)
    {
        for (int i = 0; i < tiles.Length; i++)
        {
            string code = board.Substring(i * 5, 5);
            JArray unit = units[i];
            bool chosen = unit != null && (int)unit[0] == actor;
            string key = $"{code}/{unit?[0]}/{unit?[1]}/{unit?[3]}/{unit?[5]}/{target == i}/{chosen}";
            if (previous[i] == key) continue;
            Transform tile = tiles[i];
            tile.gameObject.SetActive(true);
            bool fog = code[0] == '?';
            tile.Find("Fog").gameObject.SetActive(fog);
            Transform surface = tile.Find("Surface");
            surface.gameObject.SetActive(!fog);
            if (!fog)
            {
                float height = code[0] == 'h' ? 0.16f : code[0] == 'w' ? -0.06f : 0f;
                surface.localPosition = Vector3.up * height;
                surface.Find("Grass").gameObject.SetActive(code[0] == 'p');
                surface.Find("Hill").gameObject.SetActive(code[0] == 'h');
                surface.Find("Water").gameObject.SetActive(code[0] == 'w');
                surface.Find("City").gameObject.SetActive(code[2] == 'c');
                surface.Find("Farm").gameObject.SetActive(code[2] == 'f');
                surface.Find("Lab").gameObject.SetActive(code[2] == 'l');
                surface.Find("Road").gameObject.SetActive(code[3] == 'r');
                surface.Find("Bridge").gameObject.SetActive(code[3] == 'b');
                surface.Find("Ore").gameObject.SetActive(code[4] == '+');
                surface.Find("Target").gameObject.SetActive(target == i);
                Transform border = surface.Find("Owner");
                border.gameObject.SetActive(code[1] != '.');
                if (code[1] != '.') Paint(border, code[1] - '0');

                Transform piece = surface.Find("Unit");
                piece.gameObject.SetActive(unit != null);
                if (unit != null)
                {
                    Paint(piece.Find("Body"), (int)unit[1]);
                    piece.Find("Crown").gameObject.SetActive((int)unit[5] == 2);
                    piece.Find("Base").gameObject.SetActive(chosen);
                    int maxHp = (int)unit[1] == 4 ? 7 : (int)unit[5] == 2 ? 13 : 10;
                    float ratio = Mathf.Clamp01((float)unit[3] / maxHp);
                    Transform bar = piece.Find("Health");
                    bar.localScale = new Vector3(0.34f * ratio, 0.02f, 0.045f);
                    bar.localPosition = new Vector3(0.17f * (ratio - 1f), 0.46f, 0);
                }
            }
            previous[i] = key;
        }
    }

    void Paint(Transform part, int owner)
    {
        part.GetComponent<MeshRenderer>().sharedMaterial = factions[owner];
    }
}

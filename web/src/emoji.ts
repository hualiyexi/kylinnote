// 清单图标内置 emoji 数据与纯函数：逐字段移植 src/ui/EmojiPickerPopup.cpp 的 7 类 302 项（含中文别名），
// 顺序、分组标题、分组关键词与 Qt 完全一致，由 web/tests/emoji.test.mjs 对 C++ 源码逐字段比对；
// 另加 Web 专用的「常用」组（📁 📂 🗂 🗄，文件夹 / 清单的默认示例图标），共 306 项，扩展部分单独断言。
//
// 彩色字形不在本模块：web/src/assets/emoji/twemoji-sprite.svg（Twemoji 14.0.2，CC-BY-4.0）由 web/emoji-assets.mjs
// 从固定版本上游生成，EmojiGlyph.vue 在运行时把它注入文档后用 <use> 引用；这里不碰 DOM，Node 测试可直接导入。

export interface EmojiItem {
  emoji: string
  /** 空格分隔的中文别名；第一个别名用作无障碍名称。 */
  aliases: string
}

export interface EmojiGroup {
  id: string
  title: string
  /** 分组关键词，与 Qt 的 EmojiGroupDef::keywords 相同，参与搜索匹配。 */
  keywords: string
  items: readonly EmojiItem[]
}

/** 网格中的一个条目：emoji + 别名 + 所属分类标题与关键词（对应 Qt 的 EmojiPickerPopup::Cell）。 */
export interface EmojiCell extends EmojiItem {
  title: string
  keywords: string
}

export const EMOJI_GROUPS: readonly EmojiGroup[] = [
  // Web 新增的「常用」组（不属于 Qt 的 302 项）：文件夹 / 清单对话框的默认示例图标，与 Qt 数据分开断言。
  {
    id: 'common', title: '常用', keywords: '文件夹 文件 清单 默认',
    items: [
      { emoji: '📁', aliases: '文件夹 文件 资料' },
      { emoji: '📂', aliases: '打开文件夹 文件夹' },
      { emoji: '🗂', aliases: '文件盒 索引 分类' },
      { emoji: '🗄', aliases: '文件柜 柜子 档案' },
    ],
  },
  {
    id: 'people', title: '人物', keywords: '表情 人 脸 手',
    items: [
      { emoji: '😀', aliases: '开心 大笑 笑' },
      { emoji: '😄', aliases: '微笑 开心' },
      { emoji: '😁', aliases: '咧嘴 笑' },
      { emoji: '😆', aliases: '大笑 哈哈' },
      { emoji: '😅', aliases: '尴尬 笑 汗' },
      { emoji: '🤣', aliases: '笑趴 捧腹' },
      { emoji: '😂', aliases: '笑哭 高兴' },
      { emoji: '🙂', aliases: '微笑' },
      { emoji: '😊', aliases: '害羞 微笑' },
      { emoji: '😇', aliases: '天使 善良' },
      { emoji: '😉', aliases: '眨眼' },
      { emoji: '😍', aliases: '喜欢 爱慕 花痴' },
      { emoji: '😘', aliases: '亲亲 飞吻' },
      { emoji: '😜', aliases: '吐舌 顽皮' },
      { emoji: '🤔', aliases: '思考 想 想想' },
      { emoji: '🤨', aliases: '怀疑 挑眉' },
      { emoji: '😐', aliases: '无语 平静' },
      { emoji: '🙄', aliases: '翻白眼 白眼' },
      { emoji: '😏', aliases: '坏笑 得意' },
      { emoji: '😳', aliases: '脸红 尴尬' },
      { emoji: '😡', aliases: '生气 愤怒' },
      { emoji: '😠', aliases: '生气' },
      { emoji: '😭', aliases: '哭 大哭' },
      { emoji: '😢', aliases: '哭 难过' },
      { emoji: '😱', aliases: '尖叫 吓' },
      { emoji: '😷', aliases: '口罩 生病' },
      { emoji: '🤒', aliases: '发烧 生病' },
      { emoji: '🤕', aliases: '受伤 生病' },
      { emoji: '😈', aliases: '恶魔 坏' },
      { emoji: '👻', aliases: '鬼 幽灵' },
      { emoji: '💀', aliases: '骷髅 头骨' },
      { emoji: '👽', aliases: '外星人' },
      { emoji: '🤖', aliases: '机器人' },
      { emoji: '👍', aliases: '赞 点赞 好' },
      { emoji: '👎', aliases: '踩 不赞成' },
      { emoji: '👌', aliases: '好的 OK' },
      { emoji: '✌️', aliases: '耶 胜利' },
      { emoji: '🤞', aliases: '加油 祈愿' },
      { emoji: '🙏', aliases: '拜托 感谢 祈祷' },
      { emoji: '👏', aliases: '鼓掌' },
      { emoji: '💪', aliases: '加油 强壮 肌肉' },
    ],
  },
  {
    id: 'nature', title: '动物与自然', keywords: '动物 自然 植物 天气',
    items: [
      { emoji: '🐶', aliases: '狗 旺财' },
      { emoji: '🐱', aliases: '猫 喵' },
      { emoji: '🐭', aliases: '老鼠' },
      { emoji: '🐹', aliases: '仓鼠' },
      { emoji: '🐰', aliases: '兔子' },
      { emoji: '🦊', aliases: '狐狸' },
      { emoji: '🐻', aliases: '熊' },
      { emoji: '🐼', aliases: '熊猫' },
      { emoji: '🐨', aliases: '考拉 树袋熊' },
      { emoji: '🐯', aliases: '老虎 虎' },
      { emoji: '🦁', aliases: '狮子' },
      { emoji: '🐮', aliases: '牛' },
      { emoji: '🐷', aliases: '猪' },
      { emoji: '🐸', aliases: '青蛙' },
      { emoji: '🐵', aliases: '猴子' },
      { emoji: '🐔', aliases: '鸡' },
      { emoji: '🐧', aliases: '企鹅' },
      { emoji: '🐦', aliases: '鸟' },
      { emoji: '🐤', aliases: '小鸡' },
      { emoji: '🦆', aliases: '鸭子' },
      { emoji: '🦉', aliases: '猫头鹰' },
      { emoji: '🐢', aliases: '乌龟 龟' },
      { emoji: '🐍', aliases: '蛇' },
      { emoji: '🐙', aliases: '章鱼' },
      { emoji: '🦀', aliases: '螃蟹' },
      { emoji: '🐬', aliases: '海豚' },
      { emoji: '🐳', aliases: '鲸鱼' },
      { emoji: '🐝', aliases: '蜜蜂' },
      { emoji: '🐞', aliases: '瓢虫' },
      { emoji: '🦋', aliases: '蝴蝶' },
      { emoji: '🐌', aliases: '蜗牛' },
      { emoji: '🐜', aliases: '蚂蚁' },
      { emoji: '🌸', aliases: '樱花 花' },
      { emoji: '🌹', aliases: '玫瑰 花' },
      { emoji: '🌻', aliases: '向日葵 花' },
      { emoji: '🌷', aliases: '郁金香 花' },
      { emoji: '🍀', aliases: '四叶草 幸运' },
      { emoji: '🍁', aliases: '枫叶 秋天' },
      { emoji: '🍂', aliases: '落叶 秋天' },
      { emoji: '🍃', aliases: '叶子' },
      { emoji: '🌵', aliases: '仙人掌' },
      { emoji: '🌏', aliases: '地球 世界 亚洲' },
      { emoji: '🌙', aliases: '月亮' },
      { emoji: '⭐', aliases: '星星' },
      { emoji: '✨', aliases: '星星 闪光' },
      { emoji: '☀️', aliases: '太阳 晴天' },
      { emoji: '🌈', aliases: '彩虹' },
      { emoji: '❄️', aliases: '雪花 冬天' },
      { emoji: '☔', aliases: '雨伞 下雨' },
      { emoji: '🔥', aliases: '火 热门' },
    ],
  },
  {
    id: 'food', title: '食物', keywords: '食物 吃 水果 饮料',
    items: [
      { emoji: '🍎', aliases: '苹果' },
      { emoji: '🍊', aliases: '橘子 橙子' },
      { emoji: '🍋', aliases: '柠檬' },
      { emoji: '🍌', aliases: '香蕉' },
      { emoji: '🍉', aliases: '西瓜' },
      { emoji: '🍇', aliases: '葡萄' },
      { emoji: '🍓', aliases: '草莓' },
      { emoji: '🍒', aliases: '樱桃' },
      { emoji: '🍑', aliases: '桃子' },
      { emoji: '🍍', aliases: '菠萝' },
      { emoji: '🥝', aliases: '猕猴桃 奇异果' },
      { emoji: '🍅', aliases: '西红柿 番茄' },
      { emoji: '🥕', aliases: '胡萝卜' },
      { emoji: '🌽', aliases: '玉米' },
      { emoji: '🍞', aliases: '面包' },
      { emoji: '🥐', aliases: '牛角面包' },
      { emoji: '🧀', aliases: '奶酪' },
      { emoji: '🍳', aliases: '煎蛋' },
      { emoji: '🍔', aliases: '汉堡' },
      { emoji: '🍟', aliases: '薯条' },
      { emoji: '🍕', aliases: '披萨' },
      { emoji: '🌭', aliases: '热狗' },
      { emoji: '🌮', aliases: '墨西哥卷' },
      { emoji: '🍜', aliases: '面条' },
      { emoji: '🍲', aliases: '火锅 汤' },
      { emoji: '🍣', aliases: '寿司' },
      { emoji: '🍱', aliases: '便当' },
      { emoji: '🍤', aliases: '虾' },
      { emoji: '🍚', aliases: '米饭' },
      { emoji: '🍥', aliases: '鱼糕' },
      { emoji: '🍦', aliases: '冰淇淋' },
      { emoji: '🍰', aliases: '蛋糕' },
      { emoji: '🎂', aliases: '生日 蛋糕' },
      { emoji: '🍮', aliases: '布丁' },
      { emoji: '🍬', aliases: '糖' },
      { emoji: '🍭', aliases: '棒棒糖' },
      { emoji: '🍫', aliases: '巧克力' },
      { emoji: '🍿', aliases: '爆米花' },
      { emoji: '🍩', aliases: '甜甜圈' },
      { emoji: '🍪', aliases: '饼干' },
      { emoji: '☕', aliases: '咖啡' },
      { emoji: '🍵', aliases: '茶' },
      { emoji: '🍺', aliases: '啤酒 干杯' },
      { emoji: '🍷', aliases: '红酒' },
      { emoji: '🥂', aliases: '干杯 庆祝' },
      { emoji: '🍹', aliases: '鸡尾酒' },
    ],
  },
  {
    id: 'activity', title: '活动', keywords: '活动 运动 庆祝 音乐',
    items: [
      { emoji: '⚽', aliases: '足球' },
      { emoji: '🏀', aliases: '篮球' },
      { emoji: '🏈', aliases: '橄榄球' },
      { emoji: '⚾', aliases: '棒球' },
      { emoji: '🎾', aliases: '网球' },
      { emoji: '🏐', aliases: '排球' },
      { emoji: '🎱', aliases: '台球' },
      { emoji: '🏓', aliases: '乒乓球' },
      { emoji: '🏸', aliases: '羽毛球' },
      { emoji: '🎯', aliases: '飞镖 目标' },
      { emoji: '🎮', aliases: '游戏 手柄' },
      { emoji: '🎲', aliases: '骰子' },
      { emoji: '🎨', aliases: '调色板 画画' },
      { emoji: '🎬', aliases: '电影' },
      { emoji: '🎤', aliases: '麦克风 唱歌' },
      { emoji: '🎧', aliases: '耳机 音乐' },
      { emoji: '🎹', aliases: '钢琴 音乐' },
      { emoji: '🎸', aliases: '吉他' },
      { emoji: '🎺', aliases: '小号' },
      { emoji: '🎻', aliases: '小提琴' },
      { emoji: '🎫', aliases: '门票' },
      { emoji: '🏆', aliases: '奖杯 冠军' },
      { emoji: '🎉', aliases: '庆祝 撒花 派对' },
      { emoji: '🎊', aliases: '庆祝' },
      { emoji: '🎈', aliases: '气球 生日' },
      { emoji: '🎁', aliases: '礼物 生日' },
      { emoji: '🚩', aliases: '旗帜 红旗' },
      { emoji: '🏁', aliases: '终点' },
      { emoji: '🥇', aliases: '金牌 第一名' },
      { emoji: '🥊', aliases: '拳击' },
      { emoji: '🥋', aliases: '武术 跆拳道' },
      { emoji: '🏂', aliases: '滑雪' },
      { emoji: '🏊', aliases: '游泳' },
      { emoji: '🚴', aliases: '骑车 自行车' },
    ],
  },
  {
    id: 'travel', title: '旅行与地点', keywords: '旅行 地点 交通 建筑',
    items: [
      { emoji: '🚗', aliases: '汽车 车' },
      { emoji: '🚕', aliases: '出租车' },
      { emoji: '🚙', aliases: '越野车' },
      { emoji: '🚌', aliases: '公交车' },
      { emoji: '🚎', aliases: '无轨电车' },
      { emoji: '🏎', aliases: '赛车' },
      { emoji: '🚓', aliases: '警车' },
      { emoji: '🚑', aliases: '救护车' },
      { emoji: '🚒', aliases: '消防车' },
      { emoji: '🚐', aliases: '面包车' },
      { emoji: '🚚', aliases: '卡车' },
      { emoji: '🚛', aliases: '大货车' },
      { emoji: '🚜', aliases: '拖拉机' },
      { emoji: '🚲', aliases: '自行车' },
      { emoji: '🛴', aliases: '滑板车' },
      { emoji: '🚂', aliases: '火车' },
      { emoji: '✈️', aliases: '飞机 旅行' },
      { emoji: '🚀', aliases: '火箭 发射' },
      { emoji: '🛸', aliases: '飞碟' },
      { emoji: '⛵', aliases: '帆船' },
      { emoji: '🚤', aliases: '快艇' },
      { emoji: '🛳', aliases: '轮船' },
      { emoji: '🗺', aliases: '地图' },
      { emoji: '🗽', aliases: '自由女神' },
      { emoji: '🗼', aliases: '东京塔 塔' },
      { emoji: '🏰', aliases: '城堡' },
      { emoji: '🏯', aliases: '城楼' },
      { emoji: '🏟', aliases: '体育场' },
      { emoji: '⛺', aliases: '帐篷 露营' },
      { emoji: '🏕', aliases: '露营' },
      { emoji: '🏖', aliases: '海滩' },
      { emoji: '🏔', aliases: '雪山' },
      { emoji: '🌋', aliases: '火山' },
      { emoji: '🗻', aliases: '富士山 山' },
      { emoji: '🏠', aliases: '家 房子' },
      { emoji: '🏡', aliases: '家 房子 花园' },
      { emoji: '🏢', aliases: '办公楼 写字楼' },
      { emoji: '🏥', aliases: '医院' },
      { emoji: '🏦', aliases: '银行' },
      { emoji: '🏨', aliases: '酒店 宾馆' },
      { emoji: '🏪', aliases: '便利店' },
      { emoji: '🏫', aliases: '学校' },
      { emoji: '🏭', aliases: '工厂' },
      { emoji: '🌉', aliases: '桥 夜景' },
      { emoji: '🌃', aliases: '夜景 星空' },
      { emoji: '🌇', aliases: '日落' },
      { emoji: '🌆', aliases: '傍晚' },
    ],
  },
  {
    id: 'object', title: '物体', keywords: '物品 物体 工具 电子产品',
    items: [
      { emoji: '⌚', aliases: '手表' },
      { emoji: '📱', aliases: '手机' },
      { emoji: '💻', aliases: '电脑 笔记本' },
      { emoji: '⌨️', aliases: '键盘' },
      { emoji: '🖥', aliases: '电脑 显示器' },
      { emoji: '🖨', aliases: '打印机' },
      { emoji: '🖱', aliases: '鼠标' },
      { emoji: '💾', aliases: '保存 软盘' },
      { emoji: '💿', aliases: '光盘' },
      { emoji: '📀', aliases: '光盘' },
      { emoji: '📷', aliases: '相机 拍照' },
      { emoji: '📹', aliases: '摄像机' },
      { emoji: '🎥', aliases: '摄影机' },
      { emoji: '📞', aliases: '电话' },
      { emoji: '☎️', aliases: '电话' },
      { emoji: '📺', aliases: '电视' },
      { emoji: '📻', aliases: '收音机' },
      { emoji: '🎙', aliases: '麦克风' },
      { emoji: '⏰', aliases: '闹钟 时间' },
      { emoji: '⏳', aliases: '沙漏 时间' },
      { emoji: '📡', aliases: '天线 信号' },
      { emoji: '🔋', aliases: '电池 充电' },
      { emoji: '🔌', aliases: '插头 充电' },
      { emoji: '💡', aliases: '灯泡 主意' },
      { emoji: '🔦', aliases: '手电筒' },
      { emoji: '💎', aliases: '钻石 珠宝' },
      { emoji: '🔧', aliases: '扳手 修理' },
      { emoji: '🔨', aliases: '锤子' },
      { emoji: '🔒', aliases: '锁 加密' },
      { emoji: '🔓', aliases: '解锁' },
      { emoji: '🔑', aliases: '钥匙' },
      { emoji: '🚪', aliases: '门' },
      { emoji: '🛏', aliases: '床' },
      { emoji: '🛋', aliases: '沙发' },
      { emoji: '🚿', aliases: '淋浴' },
      { emoji: '📦', aliases: '包裹 快递' },
      { emoji: '✉️', aliases: '信 邮件' },
      { emoji: '📮', aliases: '邮筒 信箱' },
      { emoji: '📌', aliases: '图钉 标记' },
      { emoji: '📎', aliases: '回形针 附件' },
      { emoji: '✂️', aliases: '剪刀' },
      { emoji: '📚', aliases: '书 学习' },
      { emoji: '📖', aliases: '书 阅读' },
    ],
  },
  {
    id: 'symbol', title: '符号', keywords: '符号 标志 心 形状',
    items: [
      { emoji: '❤️', aliases: '爱心 喜欢' },
      { emoji: '💛', aliases: '黄心 爱心' },
      { emoji: '💚', aliases: '绿心 爱心' },
      { emoji: '💙', aliases: '蓝心 爱心' },
      { emoji: '💜', aliases: '紫心 爱心' },
      { emoji: '🖤', aliases: '黑心 爱心' },
      { emoji: '💔', aliases: '心碎 分手' },
      { emoji: '❣️', aliases: '心 强调' },
      { emoji: '💕', aliases: '爱心 恋爱' },
      { emoji: '💞', aliases: '爱心' },
      { emoji: '💓', aliases: '心动' },
      { emoji: '💗', aliases: '爱心' },
      { emoji: '💖', aliases: '爱心 闪' },
      { emoji: '💘', aliases: '爱神 丘比特' },
      { emoji: '💝', aliases: '礼物 爱心' },
      { emoji: '💯', aliases: '满分 一百分' },
      { emoji: '💢', aliases: '生气' },
      { emoji: '💥', aliases: '爆炸' },
      { emoji: '💦', aliases: '汗 水滴' },
      { emoji: '💨', aliases: '风 跑' },
      { emoji: '💣', aliases: '炸弹' },
      { emoji: '💬', aliases: '说话 对话' },
      { emoji: '💭', aliases: '想法 思考' },
      { emoji: '💤', aliases: '睡觉' },
      { emoji: '♻️', aliases: '回收 循环' },
      { emoji: '✅', aliases: '完成 对' },
      { emoji: '❌', aliases: '错 取消' },
      { emoji: '❓', aliases: '问号 疑问' },
      { emoji: '❗', aliases: '感叹 注意' },
      { emoji: '⭕', aliases: '圈 正确' },
      { emoji: '🚫', aliases: '禁止' },
      { emoji: '⚠️', aliases: '警告 注意' },
      { emoji: '🔴', aliases: '红点' },
      { emoji: '🔵', aliases: '蓝点' },
      { emoji: '⚫', aliases: '黑点' },
      { emoji: '⚪', aliases: '白点' },
      { emoji: '🎵', aliases: '音乐' },
      { emoji: '🎶', aliases: '音乐 歌曲' },
      { emoji: '➕', aliases: '加' },
      { emoji: '➖', aliases: '减' },
      { emoji: '💲', aliases: '美元 钱' },
    ],
  },
]

/** 按分类分组的条目，与 EMOJI_GROUPS 一一对应；网格在没有关键词时按这个分节显示。 */
export const EMOJI_GROUP_CELLS: readonly (readonly EmojiCell[])[] = EMOJI_GROUPS.map(group =>
  group.items.map(item => ({ ...item, title: group.title, keywords: group.keywords })))

/** 全部分类按顺序展平；搜索与网格都以这个顺序为准。 */
export const EMOJI_CELLS: readonly EmojiCell[] = EMOJI_GROUP_CELLS.flat()

export const EMOJI_COUNT = EMOJI_CELLS.length

// 判断码点是否属于常见 emoji 区段（与 Qt 的 isEmojiCodepoint 相同，另加 2300–23FF：Qt 版漏掉了杂项技术区段，
// 而内置的 ⌚ ⌨️ ⏳ ⏰ 正在其中，不加的话这四项无法从存储值里识别出来）。
export function isEmojiCodepoint(codepoint: number): boolean {
  return (codepoint >= 0x1f000 && codepoint <= 0x1faff)
    || (codepoint >= 0x2600 && codepoint <= 0x27bf)
    || (codepoint >= 0x2b00 && codepoint <= 0x2bff)
    || (codepoint >= 0x2300 && codepoint <= 0x23ff)
    || codepoint === 0x3030 || codepoint === 0x303d
    || codepoint === 0x3297 || codepoint === 0x3299
}

/** 读取 index 处的码点；代理对按 UTF-16 组合，孤立代理项原样返回（对应 Qt 的 codepointAt）。 */
export function codepointAt(text: string, index: number): { codepoint: number; length: number } {
  const first = text.charCodeAt(index)
  if (first >= 0xd800 && first <= 0xdbff && index + 1 < text.length) {
    const second = text.charCodeAt(index + 1)
    if (second >= 0xdc00 && second <= 0xdfff) {
      return { codepoint: (first - 0xd800) * 0x400 + (second - 0xdc00) + 0x10000, length: 2 }
    }
  }
  return { codepoint: first, length: 1 }
}

const VARIATION_SELECTOR = 0xfe0f
const ZERO_WIDTH_JOINER = 0x200d

/** 取文本中第一个 emoji（连同其后的变体选择符 / ZWJ 序列），没有则返回空串（移植自 Qt 的 firstEmojiIn）。 */
export function firstEmojiIn(text: string): string {
  let index = 0
  while (index < text.length) {
    const current = codepointAt(text, index)
    if (current.codepoint === VARIATION_SELECTOR || !isEmojiCodepoint(current.codepoint)) {
      // 裸变体选择符与普通字符都跳过
      index += current.length
      continue
    }
    let emoji = text.slice(index, index + current.length)
    index += current.length
    // 吸收紧随其后的变体选择符与 ZWJ 序列（如 ❤️、家庭组合）。
    while (index < text.length) {
      const next = codepointAt(text, index)
      if (next.codepoint === VARIATION_SELECTOR) {
        emoji += text.slice(index, index + next.length)
        index += next.length
      } else if (next.codepoint === ZERO_WIDTH_JOINER) {
        const after = index + next.length < text.length ? codepointAt(text, index + next.length).codepoint : 0
        if (isEmojiCodepoint(after)) {
          const afterLength = after > 0xffff ? 2 : 1
          emoji += text.slice(index, index + next.length + afterLength)
          index += next.length + afterLength
        } else {
          break
        }
      } else {
        break
      }
    }
    return emoji
  }
  return ''
}

function containsQuery(haystack: string, query: string): boolean {
  return query !== '' && haystack.toLowerCase().includes(query.toLowerCase())
}

/** 搜索匹配：分类标题 / 分类关键词 / 别名 / emoji 本身任一包含关键词（对应 Qt 的 Cell::matches）。 */
export function matchesEmoji(cell: EmojiCell, query: string): boolean {
  if (query === '') return true
  return containsQuery(cell.title, query) || containsQuery(cell.keywords, query)
    || containsQuery(cell.aliases, query) || containsQuery(cell.emoji, query)
}

/** 按当前关键词过滤，保持 EMOJI_CELLS 的顺序。 */
export function filterEmoji(cells: readonly EmojiCell[], query: string): EmojiCell[] {
  return cells.filter(cell => matchesEmoji(cell, query))
}

/** 单元格的无障碍名称与提示：第一个别名（分类标题），没有别名时为“分类 emoji”（与 Qt 相同）。 */
export function accessibleName(cell: EmojiCell): string {
  const name = cell.aliases.split(' ')[0]
  return name ? `${name}（${cell.title}）` : `${cell.title} emoji`
}

/**
 * Twemoji 的资源文件名：码点小写十六进制用 “-” 连接；不含 ZWJ 的序列去掉 FE0F，含 ZWJ 的组合保留 FE0F
 * （上游 1f3f3-fe0f-200d-1f308.svg 这类文件名即如此）。内置 306 项全部为单项序列，均命中去掉 FE0F 的文件名，
 * 由 web/emoji-assets.mjs 对上游目录逐项核验。
 */
export function twemojiId(emoji: string): string {
  const keepSelector = emoji.includes('\u200d')
  const parts: string[] = []
  for (const char of emoji) {
    const codepoint = char.codePointAt(0) as number
    if (!keepSelector && codepoint === VARIATION_SELECTOR) continue
    parts.push(codepoint.toString(16))
  }
  return parts.join('-')
}

/** 精灵图中 <symbol> 的 id 前缀；完整 id 为 `tw-1f600` 这类形式。 */
export const EMOJI_SYMBOL_PREFIX = 'tw-'

const assetIds = new Set(EMOJI_CELLS.map(cell => twemojiId(cell.emoji)))

/** 内置库中该 emoji 的资源 id；库外（含 ZWJ 组合、肤色变体）返回空串，由调用方显示默认图标。 */
export function emojiAssetId(emoji: string): string {
  const id = twemojiId(emoji)
  return emoji !== '' && assetIds.has(id) ? id : ''
}

/** 存储值（可能是历史自由文本）对应的内置条目；首个 emoji 不在库内时返回 undefined，值本身保持不变。 */
export function findEmoji(value: string): EmojiCell | undefined {
  const emoji = firstEmojiIn(value)
  if (!emoji || !assetIds.has(twemojiId(emoji))) return undefined
  return EMOJI_CELLS.find(cell => cell.emoji === emoji)
}

#!/usr/bin/env python3
"""Regenerate the small offline single-syllable lexicon (optional: pypinyin==0.55.0).

Only the single-character readings are imported. The phrase and preference lists
below belong to the desktop; its input method needs no Python or network.
"""

from collections import defaultdict
from pathlib import Path
from pypinyin import pinyin, Style

# Put common choices before the remaining GB 2312 characters. Support additional
# variants of polyphonic characters (not a contextual language model).
FREQUENT = """的一是我了人不在他有这个上们来到时大地为子中你说生国年着就那和要她出也得里后自以会家可下而过天去能对小多然于心学么之都好看起发当没成只如事把还用第样道想作种开美总从无情己面最女但现前些所同日手又行意动方期它头经长儿回位分爱老因很给名法间斯知世什两次使身者被高已亲其进此话常与活正感见明问力理尔点文几定本公特做外孩相西果走将月十实向声车整个引比或光题各动老水民公原美像今海实由教新少风里开白气场机因为间结论时别及工网同山门东音体学流关物情到如何图合欢收通下太使字运雨明看书天气早晚谢待民长思念好啊呢吧吗你好谢谢世界爱我们自己输入文档播放视频浏览动画日出音乐电影电脑笔记你好太阳是的了一在和有从去我来时用中文简体繁體雲帆霁明哔哩"""
PHRASES = """
jiming 霁明
yunfan 云帆
bilibili 哔哩哔哩
bili 哔哩
bz B站
bizhan B站
nihao 你好
nihaoshijie 你好世界
shijie 世界
zhongguo 中国
zhongwen 中文
zhonghua 中华
beijing 北京
shanghai 上海
xianggang 香港
shenzhen 深圳
guangzhou 广州
taiwan 台湾
shipin 视频
bofang 播放
bofangqi 播放器
liulan 浏览
liulanqi 浏览器
wangye 网页
wangluo 网络
wangzhan 网站
sousuo 搜索
xiazai 下载
jianpan 键盘
shubiao 鼠标
zhuomian 桌面
biji 笔记
bianjian 便笺
shuoming 说明
shuru 输入
shurufa 输入法
pinyin 拼音
xiugai 修改
ceshi 测试
xitong 系统
caozuoxitong 操作系统
ruanjian 软件
yingjian 硬件
jiyu 基于
neihe 内核
diannao 电脑
wenjian 文件
wenben 文本
baocun 保存
shuqian 书签
shezhi 设置
baiban 白板
fangyingshi 放映室
jintian 今天
mingtian 明天
zuotian 昨天
shijian 时间 事件 实践
xianzai 现在
zaoshang 早上
wanshang 晚上
wanan 晚安
zaoan 早安
zaoshanghao 早上好
wo 我
women 我们
xiexie 谢谢
huanying 欢迎
zaijian 再见
xihuan 喜欢
kuaile 快乐
shenghuo 生活
meihao 美好
meili 美丽
pengyou 朋友
ni 你 呢
di 第 地 底 低 帝
shi 是 时 事 市 诗 石 十 实 试 史
jie 界 节 解 接 姐 街
ri 日
chu 出 初 除 处 楚
ming 明 名 命 鸣
ji 机 记 几 霁 级 急 集 计
hao 好 号 浩 豪
qi 起 气 其 期 七 骑
yu 雨 与 于 语 鱼 玉 域
qu 去 区 曲 取 趣
xia 下 夏 霞
bi 笔 比 必 哔 毕 壁
li 里 力 理 李 离 立 哩
hai 海 还 孩
wang 网 往 王 望
wen 文 问 闻 温
yin 音 因 引 银 印
xing 星 行 性 形 兴 姓
ma 吗 马 码 妈
zhi 之 知 直 只 至 指
zhong 中 种 重 终
jian 见 间 件 建 简 键
de 的 地 得
le 了 乐
zai 在 再 载
cheng 程 城 成 乘 承
xin 新 心 信 欣 辛
jia 家 加 价 假 佳
zhe 这 着 者 折
me 么 麽
ba 把 吧 八 爸
huo 火 活 或 货
fan 帆 反 饭 凡 番
haiyang 海洋
taiyang 太阳
taishan 泰山
taishanrichu 泰山日出
richu 日出
riluo 日落
shandong 山东
fengjing 风景
yinyue 音乐
dianying 电影
donghua 动画
chenhang 晨航
chengshi 城市 程式
shanchuan 山川
shanshui 山水
xingkong 星空
xingchen 星辰
ziran 自然
tianqi 天气
qingtian 晴天
yuguotianqing 雨过天晴
ziyou 自由
xuexi 学习
kaifa 开发
biancheng 编程
chengxu 程序
chongqi 重启
guanji 关机
"""


def build():
    buckets = defaultdict(dict)
    for line in PHRASES.splitlines():
        if line:
            key, *words = line.split()
            buckets[key].update(dict.fromkeys(words))
    repertoire = bytes(
        b for lead in range(0xB0, 0xF8) for trail in range(0xA1, 0xFF) for b in (lead, trail)
    )
    for ch in dict.fromkeys(FREQUENT + repertoire.decode("gb2312", errors="ignore")):
        for key in pinyin(ch, style=Style.NORMAL, heteronym=True, strict=False)[0]:
            if key.isascii() and key.isalpha():
                buckets[key][ch] = None
    target = Path(__file__).resolve().parents[1] / "assets" / "pinyin.txt"
    target.write_text(
        "".join(k + " " + " ".join(buckets[k]) + "\n" for k in sorted(buckets)), encoding="utf-8"
    )
    print(
        f"{target}: {len(buckets)} keys, {sum(len(b) for b in buckets.values())} readings/phrases"
    )


if __name__ == "__main__":
    build()
